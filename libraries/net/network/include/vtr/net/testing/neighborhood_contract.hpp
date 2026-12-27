// Contract suite for the neighborhood of a network (vtr/net/neighborhood.hpp).
//
//   for (const char* name : net::testing::neighborhood_case_names)
//     CHECK(net::testing::run_neighborhood_case(fixture, name).ok());
//
// Fixture requirements:
//   net::has_neighborhood auto& network(); // on a machine that has a link with an address
//   net::link_choice choice();             // by which it is found
//   bool run(vtr::task<void>);             // drives the network until the task has ended; false
//                                          // when it does not end
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

namespace neighborhood_cases {

inline constexpr std::uint16_t mdns_port = 5353;
inline constexpr io::ipv4_address mdns_group = io::ipv4_address::from_octets(224, 0, 0, 251);

// There is a link, with a number and an address that has a prefix; a call with less room says
// the same number of links.
template <class Fixture>
vtr::task<void> lists_links(Fixture& fixture, io::testing::report& results) {
  auto around = fixture.network().neighborhood(fixture.choice());
  std::array<link_info, max_links> links{};
  const std::size_t count = around.links(links);
  VTR_CONTRACT(results, count >= 1);
  for (std::size_t i = 0; i < std::min(count, links.size()); ++i) {
    const link_info& link = links[i];
    VTR_CONTRACT(results, link.number != 0);
    VTR_CONTRACT(results, !link.ipv4.is_any() || link.ipv6_count > 0);
    VTR_CONTRACT(results, link.ipv4.is_any() || (link.ipv4_prefix > 0 && link.ipv4_prefix <= 32));
    for (std::size_t j = 0; j < i; ++j)
      VTR_CONTRACT(results, links[j].number != link.number);
  }
  VTR_CONTRACT(results, around.links({}) == count);
  // The machine's own name is one label, and the same each time.
  const own_name mine = around.called();
  VTR_CONTRACT(results, !std::string_view(mine.text()).contains('.'));
  VTR_CONTRACT(results, around.called().is(mine.text()) == (mine.text()[0] != '\0'));
  co_return;
}

// Nothing changes: the wait ends with its stop, before it and during it.
template <class Fixture>
vtr::task<void> waits_for_changes(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto around = net.neighborhood(fixture.choice());
  (void)around.links({});
  io::cancel_source stop;
  const exec::executor::deadline limit(net.loop(), stop, net.loop().now() + time::milliseconds(20));
  const bool changed = co_await around.changed(stop.token());
  VTR_CONTRACT(results, !changed);
  const bool again = co_await around.changed(stop.token());
  VTR_CONTRACT(results, !again);
  VTR_CONTRACT(results, around.sleeps() == 0);
}

// For a test that can say that the machine slept: `sleep()` does so, on the same links. Whoever
// waits is told soon after, once; a look at links() or sleeps() is one too. What did not hold, or
// null. It takes seven seconds.
template <class Network>
vtr::task<const char*> tells_of_a_sleep(Network& net, link_choice choice, void (*sleep)()) {
  auto around = net.neighborhood(choice);
  const auto told = [](Network& on, auto& of) -> vtr::task<bool> {
    io::cancel_source late;
    const exec::executor::deadline limit(on.loop(), late, on.loop().now() + time::milliseconds(20));
    co_return co_await of.changed(late.token());
  };
  (void)around.links({});
  sleep(); // before the wait
  bool changed = co_await told(net, around);
  if (!changed)
    co_return "a sleep before the wait is not told";
  if (around.sleeps() != 1)
    co_return "it is not counted";
  changed = co_await told(net, around);
  if (changed)
    co_return "it is told once more after sleeps()";
  sleep();
  (void)around.links({});
  changed = co_await told(net, around);
  if (changed)
    co_return "it is told once more after links()";
  if (around.sleeps() != 2)
    co_return "the second is not counted";
  io::cancel_source late;
  const time::instant from = net.loop().now();
  const exec::executor::deadline limit(net.loop(), late, from + time::seconds(7));
  const auto later = [](Network& on, void (*fall_asleep)()) -> vtr::task<void> {
    co_await on.loop().sleep_for(time::milliseconds(20));
    fall_asleep();
  };
  net.loop().spawn(later(net, sleep));
  changed = co_await around.changed(late.token());
  co_return changed ? nullptr : "a sleep during the wait is not told";
}

// A link that there is not.
template <class Fixture>
vtr::task<void> no_such_link(Fixture& fixture, io::testing::report& results) {
  auto around = fixture.network().neighborhood(fixture.choice());
  VTR_CONTRACT_THROWS(results, around.join(0x7ffffff0u), vtr::state_conflict, vtr::errc::not_found);
  VTR_CONTRACT_THROWS(results, around.ask(0x7ffffff0u), vtr::state_conflict, vtr::errc::not_found);
  co_return;
}

// Reads until `text` comes or a second is over; who sent it, if it came.
template <class Socket>
vtr::task<std::optional<io::ipv6_endpoint>> hears(exec::executor& loop, Socket& socket,
                                                  std::string_view text) {
  io::cancel_source late;
  const exec::executor::deadline limit(loop, late, loop.now() + time::seconds(1));
  std::array<std::byte, 64> room;
  while (true) {
    auto got = co_await socket.receive_from(vtr::lease::borrow(room), late.token());
    if (!got.status)
      co_return std::nullopt;
    if (network_cases::text_of(got.buffer) == text)
      co_return got.status->source;
  }
}

// Two programs of one machine on one link: what one says to the group comes to the other, and to
// itself, as hears_itself says.
template <class Fixture>
vtr::task<void> shares_the_group(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto around = net.neighborhood(fixture.choice());
  using neighborhood_type = decltype(around);
  std::array<link_info, max_links> links{};
  VTR_CONTRACT(results, around.links(links) >= 1);
  const link_info& link = links[0];
  if (link.ipv4.is_any())
    co_return;
  auto one = around.join(link.number);
  auto other = around.join(link.number);
  std::array<std::byte, 16> sent;
  auto out = co_await one.send_to(network_cases::holding(sent, "who is here"),
                                  {io::ipv6_address::mapped(mdns_group), mdns_port});
  VTR_CONTRACT(results, out.status && *out.status == 11);
  const io::ipv6_endpoint own(io::ipv6_address::mapped(link.ipv4), mdns_port);
  const auto other_heard = co_await hears(net.loop(), other, "who is here");
  VTR_CONTRACT(results, other_heard.has_value() == neighborhood_type::hears_itself);
  VTR_CONTRACT(results, !other_heard || *other_heard == own);
  const auto itself_heard = co_await hears(net.loop(), one, "who is here");
  VTR_CONTRACT(results, itself_heard.has_value() == neighborhood_type::hears_itself);
  VTR_CONTRACT(results, !itself_heard || *itself_heard == own);
}

// Who asks once has a port of its own, and the answer that is sent there comes to it, also when
// it comes from a socket of the group.
template <class Fixture>
vtr::task<void> asks_once(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  auto around = net.neighborhood(fixture.choice());
  if (!decltype(around)::hears_itself)
    co_return;
  std::array<link_info, max_links> links{};
  VTR_CONTRACT(results, around.links(links) >= 1);
  const link_info& link = links[0];
  if (link.ipv4.is_any())
    co_return;
  auto group = around.join(link.number);
  auto asker = around.ask(link.number);
  std::array<std::byte, 16> sent;
  auto out = co_await asker.send_to(network_cases::holding(sent, "who is lamp"),
                                    {io::ipv6_address::mapped(mdns_group), mdns_port});
  VTR_CONTRACT(results, out.status && *out.status == 11);
  const auto from = co_await hears(net.loop(), group, "who is lamp");
  VTR_CONTRACT(results, from.has_value());
  VTR_CONTRACT(results, from->port() != mdns_port && from->port() != 0);
  VTR_CONTRACT(results, link.has(from->address()));
  auto answer = co_await group.send_to(network_cases::holding(sent, "I am"), *from);
  VTR_CONTRACT(results, answer.status && *answer.status == 4);
  const auto answered = co_await hears(net.loop(), asker, "I am");
  VTR_CONTRACT(results, answered.has_value());
  VTR_CONTRACT(results,
               *answered == io::ipv6_endpoint(io::ipv6_address::mapped(link.ipv4), mdns_port));
}

} // namespace neighborhood_cases

inline constexpr const char* neighborhood_case_names[] = {
    "lists_links", "waits_for_changes", "no_such_link", "shares_the_group", "asks_once"};

// Runs the case `name` of neighborhood_case_names; the report says what did not hold.
template <class Fixture>
io::testing::report run_neighborhood_case(Fixture& fixture, std::string_view name) {
  static_assert(has_neighborhood<std::remove_cvref_t<decltype(fixture.network())>>);
  using namespace neighborhood_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(Fixture&, io::testing::report&);
  };
  const entry cases[] = {{"lists_links", &lists_links<Fixture>},
                         {"waits_for_changes", &waits_for_changes<Fixture>},
                         {"no_such_link", &no_such_link<Fixture>},
                         {"shares_the_group", &shares_the_group<Fixture>},
                         {"asks_once", &asks_once<Fixture>}};
  static_assert(std::size(cases) == std::size(neighborhood_case_names));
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
  results.expr = "no neighborhood contract case of that name";
  return results;
}

} // namespace vtr::net::testing

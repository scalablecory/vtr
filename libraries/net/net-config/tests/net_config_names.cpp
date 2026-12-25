// net_config_test: machine_name, its waits and what stands in its way, and find().
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using mdns::text_error;
using mdns::trouble;
using net::machine_name;
using net::machine_name_config;
using net::name_state;
using net::testing::addr;
using net::testing::office;
using time::milliseconds;
using time::seconds;

namespace {
constexpr random::key secret{1, 2};
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

struct told {
  name_state state;
  time::instant at;
};
// Follows a name until its run() ends or `stop`.
task<void> follow(auto& names, exec::executor& loop, std::vector<told>& out,
                  io::cancel_token stop) {
  name_state now = names.now();
  while (true) {
    out.push_back({now, loop.now()});
    const auto next = co_await names.wait_for_change(now, stop);
    if (!next)
      co_return;
    now = *next;
  }
}
bool saw(const std::vector<told>& all, trouble why) {
  for (const told& t : all)
    if (t.state.trouble == why)
      return true;
  return false;
}

// The end of a wait, with a copy of the text.
struct answer {
  bool over = false;
  std::optional<io::error> error;
  std::string name;
  io::ipv4_address address{};
  time::instant at{};
};
task<void> await_name(auto& names, exec::executor& loop, answer& out,
                      std::optional<time::duration> limit = {}, io::cancel_token stop = {}) {
  const io::outcome<const char*> got =
      limit ? co_await names.wait_for_name(*limit, stop) : co_await names.wait_for_name(stop);
  if (got)
    out.name = *got;
  else
    out.error = got.error();
  out.at = loop.now();
  out.over = true;
}
task<void> find(auto& names, exec::executor& loop, const char* name, answer& out,
                std::optional<time::duration> limit = {}, io::cancel_token stop = {}) {
  io::outcome<io::ipv4_address> got = std::unexpected(io::error::canceled);
  if (limit)
    got = co_await names.find(name, *limit, stop);
  else
    got = co_await names.find(name, stop);
  if (got)
    out.address = *got;
  else
    out.error = got.error();
  out.at = loop.now();
  out.over = true;
}

template <class Make>
std::optional<text_error> refused(Make make) {
  try {
    make();
  } catch (const invalid_argument& e) {
    for (int i = 0; i <= static_cast<int>(text_error::too_long); ++i)
      if (e.is(static_cast<text_error>(i)))
        return static_cast<text_error>(i);
  }
  return std::nullopt;
}
} // namespace

TEST_CASE("net-config: a machine gets its name once it has an address, and says why until then") {
  office o;
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  CHECK(names.now() == name_state{});
  CHECK(names.now().trouble == trouble::not_running);
  CHECK(names.name() == nullptr);
  std::vector<told> all;
  answer first;
  io::cancel_source stop;
  o.loop.spawn(await_name(names, o.loop, first));
  o.loop.spawn(names.run(stop.token()));
  o.loop.spawn(follow(names, o.loop, all, {}));
  o.run_for(seconds(20));
  CHECK(names.now().trouble == trouble::no_address);
  CHECK(!first.over);
  CHECK(!o.laptop_finds("coffee.local"));
  o.give_addresses();
  o.run_for(seconds(3));
  REQUIRE(first.over);
  CHECK_EQ(first.name, "coffee");
  CHECK(saw(all, trouble::checking));
  CHECK(!saw(all, trouble::taken));
  REQUIRE(names.name() != nullptr);
  CHECK(std::strcmp(names.name(), "coffee") == 0);
  CHECK(all.back().state.trouble == trouble::none);
  CHECK(std::strcmp(all.back().state.name, "coffee") == 0);
  CHECK(o.laptop_finds("coffee.local") == addr(2));
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: the name goes with the address, and a follower's wait with the run") {
  office o;
  o.give_addresses();
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  std::vector<told> all;
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.loop.spawn(follow(names, o.loop, all, {}));
  o.run_for(seconds(3));
  REQUIRE(names.name() != nullptr);
  o.machine.configure({});
  o.run_for(seconds(2));
  CHECK(names.now().trouble == trouble::no_address);
  CHECK(names.name() == nullptr);
  stop.request_cancel();
  CHECK(o.run_to_the_end()); // follow() ended with run()
  CHECK(all.back().state == name_state{} || all.back().state.trouble == trouble::no_address);
  CHECK(names.now().trouble == trouble::not_running);
}

TEST_CASE("net-config: another machine has the name, and this one takes the next") {
  office o;
  o.give_addresses();
  auto& other = o.add_neighbor("coffee");
  o.run_for(seconds(4));
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  std::vector<told> all;
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.loop.spawn(follow(names, o.loop, all, {}));
  o.run_for(seconds(6));
  CHECK(saw(all, trouble::taken));
  REQUIRE(names.name() != nullptr);
  CHECK(std::strcmp(names.name(), "coffee-2") == 0);
  CHECK(names.now().trouble == trouble::none);
  CHECK(std::strcmp(other.name(), "coffee") == 0);
  CHECK(o.laptop_finds("coffee-2.local") == addr(2));
  // A later check, in another network, begins without that.
  all.clear();
  names.cable_in();
  o.loop.spawn(follow(names, o.loop, all, {}));
  o.run_for(seconds(3));
  CHECK(saw(all, trouble::checking));
  CHECK(!saw(all, trouble::taken));
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a service is offered with the name, and copied but for its texts") {
  office o;
  o.give_addresses();
  auto& other = o.add_neighbor("coffee", page); // our name, and that of our service
  o.run_for(seconds(4));
  std::string host = "coffee";
  mdns::service first = page, second{.instance = "Settings", .type = "_http._tcp", .port = 81};
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = host.c_str()}, first, second);
  host = "broken"; // copied
  first = second = {};
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.run_for(seconds(8));
  REQUIRE(names.name() != nullptr);
  CHECK(std::strcmp(names.name(), "coffee-2") == 0);
  CHECK(std::strcmp(names.service_name(0), "Coffee machine (2)") == 0);
  CHECK(std::strcmp(names.service_name(1), "Settings") == 0);
  CHECK(names.service_name(2) == nullptr);
  CHECK(other.name() != nullptr);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a name or a service that is not allowed is refused with its reason") {
  office o;
  const auto host = [&](const char* name) {
    return refused(
        [&] { machine_name names(o.machine, o.loop, {.seed = secret, .hostname = name}); });
  };
  const auto offer = [&](const mdns::service& s) {
    return refused(
        [&] { machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"}, s); });
  };
  CHECK(host(nullptr) == text_error::host_name);
  CHECK(host("coffee machine") == text_error::host_name);
  CHECK(host("coffee.local") == text_error::host_name);
  CHECK(!host("coffee"));
  CHECK(!offer(page));
  CHECK(offer({.instance = nullptr, .type = "_http._tcp"}) == text_error::service_name);
  CHECK(offer({.instance = "", .type = "_http._tcp"}) == text_error::service_name);
  CHECK(offer({.instance = "a\nb", .type = "_http._tcp"}) == text_error::service_name);
  CHECK(offer({.instance = "a\x7f", .type = "_http._tcp"}) == text_error::service_name);
  const std::string longest(63, 'x'), longer(64, 'x');
  CHECK(!offer({.instance = longest.c_str(), .type = "_http._tcp"}));
  CHECK(offer({.instance = longer.c_str(), .type = "_http._tcp"}) == text_error::service_name);
  CHECK(offer({.instance = "a", .type = nullptr}) == text_error::service_type);
  CHECK(offer({.instance = "a", .type = "http"}) == text_error::service_type);
  const std::byte wrong[] = {std::byte{5}, std::byte{'a'}};
  CHECK(offer({.instance = "a", .type = "_http._tcp", .txt = wrong}) == text_error::service_text);
  std::vector<std::byte> many(1536);
  for (std::size_t i = 0; i < many.size(); i += 256)
    many[i] = std::byte{255};
  CHECK(offer({.instance = "a", .type = "_http._tcp", .txt = many}) == text_error::too_long);
}

TEST_CASE("net-config: a machine_name refuses a negative time") {
  office o;
  bool negative = false;
  try {
    machine_name names(o.machine, o.loop,
                       {.seed = secret, .hostname = "coffee", .address_poll = seconds(-1)});
  } catch (const invalid_argument& e) {
    negative = e.is(errc::invalid_argument);
  }
  CHECK(negative);
}

TEST_CASE("net-config: one machine_name on a stack, whose port and group come back") {
  auto limits = net::testing::sim_limits(net::testing::with_ipv6);
  limits.groups = 1;
  office o(1, limits);
  const machine_name_config config{.seed = secret, .hostname = "coffee"};
  for (int i = 0; i < 2; ++i) {
    machine_name names(o.machine, o.loop, config);
    bool taken = false;
    try {
      machine_name second(o.machine, o.loop, config);
    } catch (const state_conflict& e) {
      taken = e.is(errc::address_in_use);
    }
    CHECK(taken);
  }
  o.run_for(seconds(10)); // the stack has told the routers that it left
  REQUIRE(o.machine.join_group(io::ipv4_address::from_octets(239, 1, 2, 3)));
  bool full = false;
  try {
    machine_name names(o.machine, o.loop, config);
  } catch (const out_of_space&) {
    full = true;
  }
  CHECK(full);
}

TEST_CASE("net-config: a name without memory for its messages says so, and comes later") {
  office o;
  o.give_addresses();
  using pages = alloc::allocator_ref<sim::faulty_allocator<>>;
  sim::faulty_allocator<> source(1);
  source.fail_after = 0;
  machine_name<0, pages> names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"},
                               pages(source));
  std::vector<told> all;
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.loop.spawn(follow(names, o.loop, all, {}));
  o.run_for(seconds(10));
  CHECK(names.now().trouble == trouble::no_buffer);
  CHECK(source.refusals() <= 11u); // it tries once a second
  source.recover();
  o.run_for(seconds(4));
  CHECK(names.now().trouble == trouble::none);
  CHECK(names.name() != nullptr);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: with memory again and no address, a name waits for the address") {
  office o;
  using pages = alloc::allocator_ref<sim::faulty_allocator<>>;
  sim::faulty_allocator<> source(1);
  source.fail_after = 0;
  machine_name<0, pages> names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"},
                               pages(source));
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.run_for(seconds(3));
  CHECK(names.now().trouble == trouble::no_buffer);
  source.recover();
  o.run_for(seconds(3));
  CHECK(names.now().trouble == trouble::no_address);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: what stands in the way of a name, for each state") {
  using mdns::state;
  using net::detail::judge_name;
  using net::detail::unsent;
  CHECK(judge_name(state::waiting_address, false, unsent::no) == trouble::no_address);
  CHECK(judge_name(state::waiting_address, true, unsent::refused) == trouble::no_address);
  CHECK(judge_name(state::waiting_address, false, unsent::no_buffer) == trouble::no_buffer);
  CHECK(judge_name(state::probing, false, unsent::no) == trouble::checking);
  CHECK(judge_name(state::probing, true, unsent::no) == trouble::taken);
  CHECK(judge_name(state::probing, true, unsent::refused) == trouble::not_sent);
  CHECK(judge_name(state::announcing, true, unsent::no) == trouble::none);
  CHECK(judge_name(state::serving, false, unsent::no) == trouble::none);
  CHECK(judge_name(state::serving, false, unsent::refused) == trouble::not_sent);
  for (int i = 0; i <= static_cast<int>(trouble::not_sent); ++i)
    for (int j = 0; j < i; ++j)
      CHECK(std::strcmp(describe(static_cast<trouble>(i)), describe(static_cast<trouble>(j))) != 0);
}

TEST_CASE("net-config: messages that the network stack refuses are told, until one goes out") {
  office o;
  o.give_addresses();
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  auto& host = *o.network.hosts.front(); // the machine's
  host.pages.fail_after = 0;
  std::vector<lease> taken; // the stack has no buffer left to send with
  while (taken.size() < 1000) {
    lease one = host.tx.try_acquire();
    if (one.empty())
      break;
    taken.push_back(std::move(one));
  }
  REQUIRE(taken.size() < 1000u);
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.run_for(seconds(3));
  CHECK(names.stats().send_failures > 1u);
  CHECK(names.now().trouble == trouble::not_sent);
  taken.clear();
  host.pages.recover();
  names.cable_in();
  o.run_for(seconds(3));
  CHECK(names.now().trouble == trouble::none);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a wait for a name ends with its limit, its token or the run") {
  office o; // no address, so no name
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  io::cancel_source run, wait;
  o.loop.spawn(names.run(run.token()));
  answer limited, stopped, ended, after;
  o.loop.spawn(await_name(names, o.loop, limited, seconds(3)));
  o.loop.spawn(await_name(names, o.loop, stopped, std::nullopt, wait.token()));
  o.loop.spawn(await_name(names, o.loop, ended));
  o.run_for(seconds(5));
  CHECK(limited.error == io::error::timed_out);
  CHECK(!stopped.over);
  wait.request_cancel();
  o.run_for(seconds(1));
  CHECK(stopped.error == io::error::canceled);
  CHECK(!ended.over);
  run.request_cancel();
  o.run_for(seconds(1));
  CHECK(ended.error == io::error::canceled);
  o.loop.spawn(await_name(names, o.loop, after)); // nobody will bring one
  o.run_for(seconds(1));
  CHECK(after.error == io::error::canceled);
  // It runs again.
  io::cancel_source again;
  o.give_addresses();
  o.loop.spawn(names.run(again.token()));
  o.run_for(seconds(3));
  CHECK(names.name() != nullptr);
  again.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a program that tells of its address needs no look each second") {
  office o;
  machine_name names(o.machine, o.loop,
                     {.seed = secret, .hostname = "coffee", .address_poll = seconds(0)});
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.run_for(seconds(1));
  o.give_addresses();
  o.run_for(seconds(10));
  CHECK(names.now().trouble == trouble::no_address); // nobody has told
  names.address_changed();
  o.run_for(seconds(3));
  CHECK(names.name() != nullptr);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: find gives the address of a neighbor, or says that the time is over") {
  office o;
  o.give_addresses();
  auto& grinder = o.add_neighbor("grinder");
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"}); // never runs
  o.run_for(seconds(3));
  answer found, upper, missing;
  o.loop.spawn(find(names, o.loop, "grinder.local", found, seconds(3)));
  o.loop.spawn(find(names, o.loop, "GRINDER.Local", upper));
  o.loop.spawn(find(names, o.loop, "kettle.local", missing, seconds(3)));
  const time::instant start = o.loop.now();
  o.run_for(seconds(5));
  CHECK(found.address == grinder.address());
  CHECK(found.at - start < milliseconds(500));
  CHECK(upper.address == grinder.address());
  CHECK(missing.error == io::error::timed_out);
  CHECK(missing.at - start == seconds(3));
}

TEST_CASE("net-config: find asks ever more seldom until its token, and hears who comes later") {
  office o;
  o.give_addresses();
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  answer late, never;
  io::cancel_source stop;
  machine_name listener(o.network.add_host(30).net, o.loop, {.seed = {3, 3}, .hostname = "ear"});
  o.loop.spawn(listener.run(stop.token()));
  o.run_for(seconds(3));
  o.loop.spawn(find(names, o.loop, "kettle.local", never, std::nullopt, stop.token()));
  o.run_for(seconds(1000));
  // At 0, 1, 3, 7, ... 511 s.
  CHECK_EQ(listener.stats().queries, 10u);
  o.loop.spawn(find(names, o.loop, "grinder.local", late));
  o.run_for(seconds(2));
  auto& grinder = o.add_neighbor("grinder");
  o.run_for(seconds(6));
  CHECK(late.address == grinder.address());
  CHECK(!never.over);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
  CHECK(never.error == io::error::canceled);
}

TEST_CASE("net-config: find on a machine without an address, or without memory, waits for one") {
  office o;
  auto& grinder = o.add_neighbor("grinder");
  using pages = alloc::allocator_ref<sim::faulty_allocator<>>;
  sim::faulty_allocator<> source(1);
  source.fail_after = 0;
  machine_name<0, pages> names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"},
                               pages(source));
  answer found;
  o.loop.spawn(find(names, o.loop, "grinder.local", found));
  o.run_for(seconds(20));
  CHECK(source.refusals() > 20u);
  CHECK(source.refusals() <= 42u); // two a second
  source.recover();
  o.run_for(seconds(20));
  CHECK(!found.over);
  o.give_addresses();
  o.run_for(seconds(2)); // it has not begun to ask more seldom
  CHECK(found.address == grinder.address());
}

TEST_CASE("net-config: find believes nobody from another network") {
  office o;
  o.give_addresses();
  // It is on the cable, takes everybody for its neighbor, and answers for the name.
  auto& stranger = o.network.add_host(20, {io::ipv4_address::from_octets(192, 168, 7, 7), 0, {}});
  machine_name theirs(stranger.net, o.loop, {.seed = {7, 7}, .hostname = "grinder"});
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  io::cancel_source stop;
  o.loop.spawn(theirs.run(stop.token()));
  o.run_for(seconds(3));
  answer found;
  o.loop.spawn(find(names, o.loop, "grinder.local", found, seconds(3)));
  o.run_for(seconds(4));
  CHECK(theirs.stats().queries > 0u);
  CHECK(found.error == io::error::timed_out);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

namespace {
// Answers the first question that comes to the group with its own address, from `port`.
task<void> answer_from(net::stack& net, std::uint16_t port, io::ipv4_address address) {
  fixed_buffer_pool<2048, 2> pool;
  net::legacy::udp_socket heard(net.udp_bind(mdns::port));
  std::optional<net::legacy::udp_socket> other;
  if (port != mdns::port)
    other.emplace(net.udp_bind(port));
  REQUIRE(net.join_group(mdns::group));
  const auto got = co_await heard.receive_from(pool.try_acquire());
  REQUIRE(got.status);
  dns::reader r(got.buffer.bytes());
  dns::reader::question asked;
  REQUIRE(r.read_header() && r.read_question(asked));
  lease message = pool.try_acquire();
  dns::writer w(message.spare());
  w.write_header({.flags = 0x8400, .ancount = 1});
  std::byte octets[4];
  store_be32(octets, address.value);
  w.write_record(asked.qname, dns::type_a, dns::class_in, 10, octets);
  message.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await (other ? *other : heard).send_to(std::move(message), got.status->source);
}
} // namespace

TEST_CASE("net-config: find takes an answer from port 5353 alone") {
  for (const std::uint16_t port : {std::uint16_t{5353}, std::uint16_t{40000}}) {
    office o;
    o.give_addresses();
    machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
    o.loop.spawn(answer_from(o.network.add_host(30).net, port, addr(30)));
    answer found;
    o.loop.spawn(find(names, o.loop, "grinder.local", found, seconds(3)));
    CHECK(o.run_to_the_end()); // the question has been answered
    if (port == mdns::port)
      CHECK(found.address == addr(30));
    else
      CHECK(found.error == io::error::timed_out);
  }
}

TEST_CASE("net-config: a name that is none under .local is refused where find is called") {
  office o;
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  const std::string label(64, 'x');
  const std::string long_label = label + ".local";
  for (const char* name : {static_cast<const char*>(nullptr), "", "local", ".local", "grinder",
                           "grinder.com", "a..local", long_label.c_str()}) {
    int thrown = 0;
    try {
      (void)names.find(name);
    } catch (const invalid_argument&) {
      ++thrown;
    }
    try {
      (void)names.find(name, seconds(1));
    } catch (const invalid_argument&) {
      ++thrown;
    }
    CHECK_EQ(thrown, 2);
  }
  (void)names.find("a.b.local"); // odd, and allowed
}

namespace {
task<void> address_and_name(auto& address, auto& names, io::cancel_token stop) {
  io::linked_cancel_source both(stop);
  co_await exec::when_all(both.source(), names.run(both.token()), address.run(both.token()));
}
} // namespace

TEST_CASE("net-config: with an address of a server, the goodbye goes out before the address goes") {
  office o;
  net::any_address address(o.machine, o.card, o.loop, {.seed = secret});
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"}, page);
  io::cancel_source stop;
  o.loop.spawn(address_and_name(address, names, stop.token()));
  o.run_for(seconds(20));
  CHECK(o.laptop_finds("coffee.local") == addr(50));
  stop.request_cancel();
  CHECK(o.run_to_the_end());
  CHECK(o.machine.interface().address.is_any());
  CHECK_EQ(names.stats().goodbyes, 1u);
  CHECK_EQ(names.stats().send_failures, 0u);
}

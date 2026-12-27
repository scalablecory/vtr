// net_config_test: service_browser over a machine_name's port, and lone_service_browser.
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::lone_service_browser;
using net::machine_name;
using net::service_browser;
using net::testing::addr;
using net::testing::office;
using time::milliseconds;
using time::seconds;

namespace {
constexpr random::key secret{1, 2};
constexpr mdns::service laser{.instance = "Laser", .type = "_ipp._tcp", .port = 631};
constexpr mdns::service inkjet{.instance = "Inkjet", .type = "_ipp._tcp", .port = 631};
constexpr mdns::service beans{.instance = "Beans", .type = "_beans._tcp", .port = 7000};

// What a program was told, a line for each piece of news: "found Laser 631".
struct diary {
  std::vector<std::string> lines;
  std::vector<time::instant> at;
  std::optional<io::error> end;
};
task<void> keep(auto& browser, exec::executor& loop, diary& out, io::cancel_token stop = {}) {
  while (true) {
    const auto news = co_await browser.next(stop);
    if (!news) {
      out.end = news.error();
      co_return;
    }
    out.lines.push_back(std::string(describe(news->what)) + " " + news->name + " " +
                        std::to_string(news->address.port()));
    out.at.push_back(loop.now());
  }
}
task<void> next_within(auto& browser, time::duration limit, std::optional<io::error>& out) {
  const auto news = co_await browser.next(limit);
  if (!news)
    out = news.error();
}
std::vector<std::string> listed(auto& browser) {
  std::vector<std::string> out;
  browser.each([&](const net::service& s) { out.emplace_back(s.name); });
  return out;
}
using lines = std::vector<std::string>;

// A machine with a name and two browsers.
struct lab {
  office place;
  machine_name<> names{place.machine, place.loop, {.seed = secret, .hostname = "coffee"}};
  service_browser printers{names, "_ipp._tcp"};
  service_browser shops{names, "_beans._tcp"};
  io::cancel_source stop;
  void start() {
    place.loop.spawn(names.run(stop.token()));
    place.loop.spawn(printers.run(stop.token()));
    place.loop.spawn(shops.run(stop.token()));
  }
  bool end() {
    stop.request_cancel();
    return place.run_to_the_end();
  }
};

// `words` from `port` of the machine `net` to `to`.
task<void> say(net::stack& net, buffer_pool& pool, std::uint16_t port, io::ipv4_address to,
               mdns::testing::message words) {
  net::legacy::udp_socket socket(net.udp_bind(port));
  lease message = pool.try_acquire();
  const std::span<const std::byte> bytes = words.bytes();
  std::memcpy(message.append(static_cast<std::uint32_t>(bytes.size())).data(), bytes.data(),
              bytes.size());
  (void)co_await socket.send_to(std::move(message), {to, mdns::port});
}
// A question for "_ipp._tcp".
mdns::testing::message question() {
  mdns::testing::message m(0);
  m.question(mdns::testing::named("_ipp._tcp.local"), dns::type_ptr);
  return m;
}
} // namespace

TEST_CASE("net-config: two browsers of one name each hear of their own type") {
  lab t;
  t.place.give_addresses();
  t.place.add_neighbor("printer", laser);
  t.place.add_neighbor("roaster", beans);
  diary printed, bought;
  t.start();
  t.place.loop.spawn(keep(t.printers, t.place.loop, printed));
  t.place.loop.spawn(keep(t.shops, t.place.loop, bought));
  t.place.run_for(seconds(5));
  CHECK(printed.lines == lines{"found Laser 631"});
  CHECK(bought.lines == lines{"found Beans 7000"});
  CHECK(listed(t.printers) == lines{"Laser"});
  auto& second = t.place.add_neighbor("other", inkjet);
  t.place.run_for(seconds(5));
  CHECK(printed.lines == lines{"found Laser 631", "found Inkjet 631"});
  second.switch_off();
  t.place.run_for(seconds(5));
  CHECK_EQ(printed.lines.back(), "gone Inkjet 631");
  CHECK_EQ(printed.lines.size(), 3u);
  CHECK(t.end());
  CHECK(printed.end == io::error::canceled); // the runs are over
}

TEST_CASE("net-config: a service whose machine has lost its power goes when its time is over") {
  lab t;
  t.place.give_addresses();
  auto& printer = t.place.add_neighbor("printer", laser);
  diary told;
  t.start();
  t.place.loop.spawn(keep(t.printers, t.place.loop, told));
  t.place.run_for(seconds(5));
  printer.pull_plug();
  const time::instant pulled = t.place.loop.now();
  t.place.run_for(seconds(200));
  REQUIRE(told.lines == (lines{"found Laser 631", "gone Laser 631"}));
  CHECK(told.at.back() - pulled <= seconds(120));
  CHECK(told.at.back() - pulled > seconds(100));
  CHECK(listed(t.printers).empty());
  CHECK(t.end());
}

TEST_CASE("net-config: next ends with its limit, its token or the run, and tells what is left") {
  lab t;
  t.place.give_addresses();
  t.start();
  std::optional<io::error> limited;
  diary stopped, ended;
  io::cancel_source wait;
  const time::instant start = t.place.loop.now();
  t.place.loop.spawn(next_within(t.shops, seconds(2), limited));
  t.place.loop.spawn(keep(t.printers, t.place.loop, stopped, wait.token()));
  t.place.run_for(seconds(3));
  CHECK(limited == io::error::timed_out);
  CHECK(t.place.loop.now() - start < seconds(4));
  wait.request_cancel();
  t.place.run_for(seconds(1));
  CHECK(stopped.end == io::error::canceled);
  // Nobody asks for the news while it comes.
  t.place.add_neighbor("printer", laser);
  t.place.run_for(seconds(5));
  t.stop.request_cancel();
  t.place.run_for(seconds(1));
  t.place.loop.spawn(keep(t.printers, t.place.loop, ended));
  t.place.run_for(seconds(1));
  CHECK(ended.lines == lines{"found Laser 631"});
  CHECK(ended.end == io::error::canceled);
  CHECK(t.end());
}

TEST_CASE("net-config: a browser asks from its machine's first address on, and anew at another") {
  lab t;
  t.start();
  t.place.run_for(seconds(100));
  CHECK_EQ(t.printers.stats().questions, 0u);
  t.place.give_addresses();
  t.place.run_for(seconds(5));
  const auto first = t.printers.stats().questions; // at about 0, 1 and 3 s
  CHECK_EQ(first, 3u);
  t.place.run_for(seconds(1000));
  const auto later = t.printers.stats().questions;
  CHECK(later <= first + 8);
  t.place.machine.configure({addr(3), 24, {}});
  t.place.run_for(seconds(5));
  CHECK_EQ(t.printers.stats().questions, later + 3);
  CHECK(t.end());
}

TEST_CASE("net-config: a browser with room for one leaves the next out, and counts it") {
  office o;
  o.give_addresses();
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  service_browser printers(names, "_ipp._tcp", {.most = 1});
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.loop.spawn(printers.run(stop.token()));
  o.add_neighbor("printer", laser);
  o.run_for(seconds(5));
  CHECK_EQ(printers.left_out(), 0u);
  o.add_neighbor("other", inkjet);
  o.run_for(seconds(5));
  CHECK(printers.left_out() > 0u);
  CHECK(listed(printers) == lines{"Laser"});
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a browser is refused exactly the config that is not valid") {
  office o;
  const auto refused = [&](const net::lone_browser_config& config) {
    try {
      const lone_service_browser printers(o.machine, o.loop, config);
      return false;
    } catch (const vtr::invalid_argument&) {
      return true;
    }
  };
  for (const std::uint32_t most : {0u, 1u})
    for (const char* const type : {"_ipp._tcp", "ipp"}) {
      const net::lone_browser_config config{.seed = secret, .type = type, .most = most};
      CHECK_EQ(config.valid(), most == 1 && type[0] == '_');
      CHECK_EQ(refused(config), !config.valid());
    }
  CHECK((net::lone_browser_config{.seed = secret, .type = net::kind::printers}.valid()));
}

TEST_CASE("net-config: a browser without memory tries once a second, and asks later") {
  office o;
  o.give_addresses();
  o.add_neighbor("printer", laser);
  o.run_for(seconds(3));
  using pages = alloc::allocator_ref<sim::faulty_allocator<>>;
  sim::faulty_allocator<> source(1);
  source.fail_after = 0;
  net::basic_lone_service_browser<alloc::default_pool, pages> printers(
      o.machine, o.loop, {.seed = secret, .type = "_ipp._tcp"}, {}, pages(source));
  io::cancel_source stop;
  o.loop.spawn(printers.run(stop.token()));
  o.run_for(seconds(20));
  CHECK_EQ(printers.stats().questions, 0u);
  CHECK(source.refusals() > 20u);
  CHECK(source.refusals() <= 45u);
  CHECK(printers.trouble() == mdns::trouble::no_buffer);
  source.recover();
  o.run_for(seconds(3));
  CHECK(listed(printers) == lines{"Laser"});
  CHECK(printers.trouble() == mdns::trouble::none);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a browser whose questions the network stack refuses says so, until one goes "
          "out") {
  office o;
  o.give_addresses();
  lone_service_browser printers(o.machine, o.loop, {.seed = secret, .type = "_ipp._tcp"});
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
  o.loop.spawn(printers.run(stop.token()));
  o.run_for(seconds(3));
  CHECK(printers.trouble() == mdns::trouble::not_sent);
  taken.clear();
  host.pages.recover();
  o.run_for(seconds(10));
  CHECK(printers.trouble() == mdns::trouble::none);
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a service that says no text is told of in five seconds, though nobody says "
          "more") {
  lab t;
  t.place.give_addresses();
  fixed_buffer_pool<2048, 4> pool;
  net::stack& other = t.place.network.add_host(30).net;
  diary told;
  t.start();
  t.place.loop.spawn(keep(t.printers, t.place.loop, told));
  t.place.run_for(seconds(1));
  mdns::testing::message words;
  words.printer("Laser", "laser.local", addr(30)); // and no text
  t.place.loop.spawn(say(other, pool, 5353, mdns::group, std::move(words)));
  t.place.run_for(seconds(5));
  CHECK(told.lines == lines{"found Laser 631"});
  CHECK(t.end());
}

TEST_CASE("net-config: a lone browser needs no name, and gets an address meanwhile") {
  office o;
  o.add_neighbor("printer", laser);
  {
    lone_service_browser printers(o.machine, o.loop, {.seed = secret, .type = "_ipp._tcp"});
    diary told;
    io::cancel_source stop;
    o.loop.spawn(printers.run(stop.token()));
    o.loop.spawn(keep(printers, o.loop, told));
    o.run_for(seconds(10));
    CHECK_EQ(printers.stats().questions, 0u);
    o.give_addresses();
    o.run_for(seconds(3));
    CHECK(told.lines == lines{"found Laser 631"});
    CHECK(printers.stats().questions > 0u);
    stop.request_cancel();
    CHECK(o.run_to_the_end());
    CHECK(told.end == io::error::canceled);
    bool taken = false;
    try {
      machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
    } catch (const state_conflict& e) {
      taken = e.is(errc::address_in_use);
    }
    CHECK(taken);
  }
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
}

TEST_CASE("net-config: a type that is none is refused, and leaves the name as it was") {
  office o;
  machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
  int refused = 0;
  try {
    service_browser printers(names, "printers");
  } catch (const invalid_argument& e) {
    refused += e.is(mdns::text_error::service_type) ? 1 : 0;
  }
  try {
    service_browser printers(names, "_ipp._tcp", {.most = 0});
  } catch (const invalid_argument&) {
    ++refused;
  }
  CHECK_EQ(refused, 2);
  // They have left the list of browsers: messages go to the ones that are there.
  service_browser printers(names, "_ipp._tcp");
  o.give_addresses();
  io::cancel_source stop;
  o.loop.spawn(names.run(stop.token()));
  o.loop.spawn(printers.run(stop.token()));
  o.add_neighbor("printer", laser);
  o.run_for(seconds(5));
  CHECK(listed(printers) == lines{"Laser"});
  stop.request_cancel();
  CHECK(o.run_to_the_end());
}

TEST_CASE("net-config: a browser believes nobody from another network") {
  lab t;
  t.place.give_addresses();
  auto& stranger =
      t.place.network.add_host(20, {io::ipv4_address::from_octets(192, 168, 7, 7), 0, {}});
  machine_name theirs(stranger.net, t.place.loop, {.seed = {7, 7}, .hostname = "trap"}, laser);
  t.place.loop.spawn(theirs.run(t.stop.token()));
  t.start();
  t.place.run_for(seconds(10));
  CHECK(theirs.stats().queries > 0u);
  CHECK(listed(t.printers).empty());
  CHECK(t.end());
}

namespace {
task<void> browse_for(auto& printers, exec::executor& loop, time::duration time) {
  io::cancel_source stop;
  exec::executor::deadline end(loop, stop, loop.now() + time);
  co_await printers.run(stop.token());
}
} // namespace

TEST_CASE("net-config: a browser whose clock moves on at each look asks, and then sleeps") {
  office o;
  o.give_addresses();
  sim::virtual_clock clock(o.network.w);
  clock.move_at_each_reading(time::microseconds(1)); // as a real one does
  exec::executor loop{time::clock_ref(clock)};
  lone_service_browser printers(o.machine, loop, {.seed = secret, .type = "_ipp._tcp"});
  exec::run(loop, browse_for(printers, loop, seconds(5)), o.network.w, o.machine);
  exec::drain(loop, o.network.w, o.machine);
  CHECK_EQ(printers.stats().questions, 3u); // at about 0, 1 and 3 s
  CHECK(clock.readings() < 1000);
}

TEST_CASE("net-config: a neighbor's name that would steer a display does not reach the program") {
  // U+009B, which some terminals take for the start of a command, and U+202E, which turns
  // the text after it around.
  constexpr const char* label = "La\xc2\x9b"
                                "2Jser\xe2\x80\xae";
  lab t;
  t.place.give_addresses();
  t.place.add_neighbor("printer", {.instance = label, .type = "_ipp._tcp", .port = 631});
  t.start();
  diary heard;
  std::string raw;
  t.place.loop.spawn(keep(t.printers, t.place.loop, heard));
  t.place.run_for(seconds(5));
  CHECK(heard.lines == lines{"found La?2Jser? 631"});
  t.printers.each([&](const net::service& s) { raw = s.label(); });
  CHECK_EQ(raw, std::string(label));
  CHECK(t.end());
}

TEST_CASE("net-config: another's question counts for a browser only when all hear the answers") {
  for (const bool lone : {false, true}) {
    // From port 5353 to the group; from another port, whose answers go there; to us alone.
    int suppressed[3] = {};
    for (int way = 0; way < 3; ++way) {
      office o;
      o.give_addresses();
      fixed_buffer_pool<2048, 4> pool;
      net::stack& other = o.network.add_host(30).net;
      io::cancel_source stop;
      const auto port = static_cast<std::uint16_t>(way == 1 ? 40000 : 5353);
      const io::ipv4_address to = way == 2 ? addr(2) : mdns::group;
      const auto look = [&](auto& printers) {
        o.run_for(milliseconds(2)); // before the first question, which goes at 20 ms or later
        o.loop.spawn(say(other, pool, port, to, question()));
        o.run_for(seconds(1));
        suppressed[way] = static_cast<int>(printers.stats().suppressed);
        stop.request_cancel();
        CHECK(o.run_to_the_end());
      };
      if (lone) {
        lone_service_browser printers(o.machine, o.loop, {.seed = secret, .type = "_ipp._tcp"});
        o.loop.spawn(printers.run(stop.token()));
        look(printers);
      } else {
        machine_name names(o.machine, o.loop, {.seed = secret, .hostname = "coffee"});
        service_browser printers(names, "_ipp._tcp");
        o.loop.spawn(names.run(stop.token()));
        o.loop.spawn(printers.run(stop.token()));
        look(printers);
      }
    }
    CHECK_EQ(suppressed[0], 1);
    CHECK_EQ(suppressed[1], 0);
    CHECK_EQ(suppressed[2], 0);
  }
}

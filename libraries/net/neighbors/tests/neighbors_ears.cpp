// net::service_browser on a network that fails, and with services that say less than most do, or
// that are thousands: what the program is told, and when.
#include <vtr/neighbors/find_services.hpp>
#include <vtr/neighbors/service_browser.hpp>

#include <array>
#include <coroutine>
#include <cstring>
#include <ctime>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using mdns::testing::instance;
using mdns::testing::message;
using net::testing::made_up_link;
using net::testing::made_up_network;
using neighbor = net::testing::made_up_neighbor;
using lines = std::vector<std::string>;

namespace {

enum class fault { none, send_throws, send_fails, ipv6_send_fails, receive_fails };

// A made-up network whose group sockets fail as told.
struct failing_socket {
  using endpoint_type = io::ipv6_endpoint;
  template <class In, class Result>
  struct wait {
    In in;
    fault how; // none: it goes on as it would
    bool await_ready() { return how != fault::none || in.await_ready(); }
    auto await_suspend(std::coroutine_handle<> waiter) { return in.await_suspend(waiter); }
    Result await_resume() {
      if (how == fault::send_throws)
        vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
      if (how != fault::none)
        return Result{std::unexpected(io::error::network_unreachable), {}};
      return in.await_resume();
    }
  };
  using receiving = wait<io::slot_awaiter<net::testing::detail::group_receive_ops>,
                         io::completion<io::datagram_info<io::ipv6_endpoint>>>;
  using sending =
      wait<io::slot_awaiter<net::testing::detail::group_send_ops>, io::completion<std::size_t>>;

  receiving receive_from(vtr::lease room, io::cancel_token stop = {}) {
    return {in.receive_from(std::move(room), stop),
            *how == fault::receive_fails ? fault::receive_fails : fault::none};
  }
  sending send_to(vtr::lease what, const io::ipv6_endpoint& to, io::cancel_token stop = {}) {
    ++*sends;
    const bool fails = *how == fault::send_throws || *how == fault::send_fails ||
                       (*how == fault::ipv6_send_fails && !to.address().is_v4_mapped());
    return {in.send_to(std::move(what), to, stop), fails ? *how : fault::none};
  }
  io::ipv6_endpoint local_endpoint() const noexcept { return in.local_endpoint(); }

  net::testing::made_up_group_socket in;
  const fault* how;
  int* sends;
};
struct failing_neighborhood {
  using socket_type = failing_socket;
  static constexpr bool hears_itself = net::testing::made_up_neighborhood::hears_itself;
  std::size_t links(std::span<net::link_info> out) noexcept { return in.links(out); }
  task<bool> changed(io::cancel_token stop) { return in.changed(stop); }
  std::uint32_t sleeps() noexcept { return in.sleeps(); }
  failing_socket join(unsigned number) { return {in.join(number), how, sends}; }
  failing_socket ask(unsigned number) { return {in.ask(number), how, sends}; }
  [[nodiscard]] net::own_name called() const noexcept { return in.called(); }

  net::testing::made_up_neighborhood in;
  const fault* how;
  int* sends;
};
struct failing_network {
  exec::executor& loop() noexcept { return on->loop(); }
  auto& entropy() noexcept { return on->entropy(); }
  failing_neighborhood neighborhood(const net::link_choice& which = {}) noexcept {
    return {on->neighborhood(which), &how, &sends};
  }
  made_up_network* on;
  fault how = fault::none;
  int sends = 0;
};

net::link_info cable_of(made_up_network& net) {
  std::array<net::link_info, net::max_links> links{};
  const std::size_t count = net.neighborhood().links(links);
  for (const net::link_info& each : std::span(links).first(count))
    if (each.ipv4 == net.address_on(made_up_link::cable))
      return each;
  REQUIRE(false);
  return {};
}

// Another program of this computer, which says any message to everybody, or to one address.
struct mouth {
  explicit mouth(made_up_network& net)
      : around(net.neighborhood()), socket(around.join(cable_of(net).number)) {}
  task<void> say(message what, io::ipv4_address to = mdns::group) {
    vtr::lease out = pool.try_acquire();
    const auto bytes = what.bytes();
    std::memcpy(out.spare().data(), bytes.data(), bytes.size());
    out.commit(static_cast<std::uint32_t>(bytes.size()));
    (void)co_await socket.send_to(std::move(out), {io::ipv6_address::mapped(to), mdns::port});
  }
  paged_buffer_pool<alloc::pages> pool{9100};
  net::testing::made_up_neighborhood around;
  net::testing::made_up_group_socket socket;
};

// A browser at work, and what its next() told.
struct diary {
  template <class Network>
  explicit diary(made_up_network& on, Network& of) : net(&on), browser(of, "_ipp._tcp") {
    on.loop().spawn(work(*this));
    on.loop().spawn(keep(*this));
  }
  static task<void> work(diary& self) { co_await self.browser.run(self.stop.token()); }
  static task<void> keep(diary& self) {
    while (const auto news = co_await self.browser.next())
      self.told.push_back(std::string(describe(news->what)) + " " + news->name);
    self.over = true;
  }
  task<void> end() {
    stop.request_cancel();
    while (!over)
      (void)co_await net->loop().sleep_for(10_ms);
  }
  made_up_network* net;
  net::service_browser browser;
  io::cancel_source stop;
  lines told;
  bool over = false;
};

const io::ipv4_address nine = io::ipv4_address::from_octets(192, 0, 2, 9);

task<void> without_text(made_up_network& net) {
  diary printers(net, net);
  mouth other(net);
  co_await net.loop().sleep_for(500_ms);
  co_await other.say(message()
                         .ptr(instance("Laser"))
                         .srv(instance("Laser"), "laser.local", 631, 4500)
                         .a("laser.local", nine, 4500));
  co_await net.loop().sleep_for(5_s);
  CHECK(printers.told == lines{"found Laser"});
  co_await printers.end();
}

// The answer to a question that came to this computer alone goes to its asker alone (RFC 6762 7.3).
task<void> asked_alone(made_up_network& net) {
  for (const bool alone : {false, true}) {
    mouth other(net); // before the browser: the last that listens gets what goes to one address
    diary printers(net, net);
    for (int i = 0; i < 40; ++i) {
      co_await other.say(
          message(0).question(mdns::testing::named("_ipp._tcp.local"), dns::type_ptr),
          alone ? net.address_on(made_up_link::cable) : mdns::group);
      co_await net.loop().sleep_for(50_ms);
    }
    CHECK_EQ(printers.browser.stats().suppressed > 0, !alone);
    co_await printers.end();
  }
}

// The run ends while a service that is good on its link alone may still get a better address.
task<void> ends_early(made_up_network& net) {
  diary printers(net, net);
  mouth other(net);
  co_await net.loop().sleep_for(500_ms);
  co_await other.say(message()
                         .ptr(instance("Laser"))
                         .srv(instance("Laser"), "laser.local", 631)
                         .txt(instance("Laser"), std::string_view("\0", 1))
                         .a("laser.local", io::ipv4_address::from_octets(169, 254, 9, 9)));
  co_await net.loop().sleep_for(100_ms);
  CHECK(printers.told.empty());
  co_await printers.end();
  CHECK(printers.told == lines{"found Laser"});
}

// What a list throws: its code, or nothing.
task<std::optional<net::look_error>> look(failing_network& net) {
  try {
    (void)co_await net::find_services(net, "_ipp._tcp");
  } catch (const vtr::failure& e) {
    for (const auto code : {net::look_error::not_heard, net::look_error::no_network,
                            net::look_error::no_memory, net::look_error::not_allowed})
      if (e.is(code))
        co_return code;
  }
  co_return std::nullopt;
}

task<void> says_that_it_fails(made_up_network& on) {
  failing_network net{&on};
  for (const fault how : {fault::send_throws, fault::send_fails, fault::receive_fails}) {
    net.how = how;
    net.sends = 0;
    CHECK(co_await look(net) == net::look_error::not_heard);
    CHECK(net.sends >= 1);
    CHECK(net.sends <= 20); // and it does not spin
    diary printers(on, net);
    co_await on.loop().sleep_for(10_s);
    CHECK(printers.browser.trouble() == mdns::trouble::not_sent);
    CHECK_EQ(std::string_view(describe(printers.browser.trouble())),
             "this machine's network stack fails to send or to receive"); // whichever it is
    CHECK(printers.told.empty()); // it announced itself before
    // Once it goes again, so does the browser, and says so.
    net.how = fault::none;
    co_await on.loop().sleep_for(60_s);
    CHECK(printers.browser.trouble() == mdns::trouble::none);
    CHECK(printers.told == lines{"found Kitchen printer"});
    co_await printers.end();
  }
  // Half of it is enough.
  net.how = fault::ipv6_send_fails;
  const auto half = co_await look(net);
  CHECK(!half);
  diary printers(on, net);
  co_await on.loop().sleep_for(10_s);
  CHECK(printers.browser.trouble() == mdns::trouble::none);
  CHECK_EQ(printers.told.size(), 1u);
  co_await printers.end();
}

// Thousands of services from the network at once: `count` of them at one host.
void hear_many(net::service_browser& browser, std::size_t at, int count, time::instant now) {
  for (int made = 0; made < count;) {
    message some;
    for (int i = 0; i < 10; ++i, ++made) {
      const dns::name name = instance("P" + std::to_string(made));
      some.ptr(name).srv(name, "many.local", 631).txt(name, std::string_view("\0", 1));
    }
    some.a("many.local", nine);
    browser.book().heard(at, some.bytes(), io::ipv6_address::mapped(nine), now);
  }
}

task<void> takes_turns(made_up_network& net) {
  constexpr int count = 2000;
  net::service_browser browser(net, "_ipp._tcp");
  const std::size_t at = browser.book().open(cable_of(net), net.loop().now());
  hear_many(browser, at, count, net.loop().now());
  int turns = 0;
  bool over = false;
  net.loop().spawn([](made_up_network& on, int& taken, const bool& end) -> task<void> {
    while (!end) {
      ++taken;
      co_await on.loop().yield();
    }
  }(net, turns, over));
  (void)co_await browser.next();
  const int before_the_first = turns;
  CHECK(before_the_first >= 2 * count / 64); // each is looked at twice: heard, and arranged
  for (int i = 1; i < count; ++i)
    (void)co_await browser.next();
  CHECK(turns - before_the_first >= count / 64 - 1);
  over = true;
  co_await net.loop().sleep_for(1_ms);
  browser.book().close(at, net.loop().now());
}

} // namespace

TEST_CASE("services: one that says no text is told of in five seconds, though nobody says more") {
  made_up_network net;
  net::run(net, [&](auto& on) { return without_text(on); });
}

TEST_CASE("services: a question to this computer alone does not count as asked for all") {
  made_up_network net;
  net::run(net, [&](auto& on) { return asked_alone(on); });
}

TEST_CASE("services: what still waits for a better address is told when the run ends") {
  made_up_network net;
  net::run(net, [&](auto& on) { return ends_early(on); });
}

TEST_CASE("services: a computer that cannot ask or cannot hear says so, and not that nobody is "
          "there") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall",
                   {.offers = {{"Kitchen printer", "_ipp._tcp", 631, {"ty=Model 5"}}}});
  net::run(net, [&](auto& on) { return says_that_it_fails(on); });
}

TEST_CASE("services: thousands leave other tasks their turns") {
  made_up_network net;
  net::run(net, [&](auto& on) { return takes_turns(on); });
}

TEST_CASE("services: sixteen thousand cost a share of a second, and not the square of that") {
  made_up_network net;
  net::service_browser browser(net, "_ipp._tcp");
  const time::instant now = net.loop().now();
  const std::size_t at = browser.book().open(cable_of(net), now);
  const std::clock_t began = std::clock();
  hear_many(browser, at, 16000, now);
  int there = 0;
  browser.each([&](const net::service&) { ++there; });
  CHECK_EQ(there, 16000);
  for (int i = 0; i < 100; ++i) { // and one that changes costs its own share
    const std::string text = std::string("\2x") + static_cast<char>('0' + i % 2);
    browser.book().heard(at, message().txt(instance("P7"), text).bytes(),
                         io::ipv6_address::mapped(nine), now + time::seconds(2 * i));
    browser.each([](const net::service&) {});
  }
  const double seconds = static_cast<double>(std::clock() - began) / CLOCKS_PER_SEC;
  CHECK(seconds < 5); // with work that grows with the square it is a minute, optimized
  browser.book().close(at, now);
}

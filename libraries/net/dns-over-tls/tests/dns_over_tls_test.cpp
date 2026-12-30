// dns::over_tls on a made-up network: programs look their names up in private through each
// finished call that takes a name, and when that cannot be, the failure that reaches `main` says
// why. The network's own name servers are silent throughout, so whatever is asked in the clear
// finds nothing and takes 10 s.
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/dns/over_tls.hpp>
#include <vtr/dns/testing/private_server.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/net/told_time.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/ntp/testing/time_server.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/testing/test_credentials.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/kept_in.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using namespace vtr::literals;
using dns::privacy_error;
using dns::testing::private_server;
using net::testing::made_up_network;

namespace {

constexpr std::string_view there = "192.0.2.53";

struct lab {
  made_up_network net;
  private_server names{net, there, "dns.example"};
  web::testing::server shop{net, "https://shop.example"};
  lab() {
    net.names_silent();
    shop.answer("/", "open");
  }
};

task<std::string> visit(auto& net) {
  web::client web(net);
  auto page = co_await web.get("https://shop.example/", {.within = 25_s});
  co_return std::string(co_await page.text());
}
// The program of a person who wants private names, with one server.
task<std::string> visit_in_private(auto& plain, dns::tls_server server = {.address = there,
                                                                          .name = "dns.example"}) {
  dns::over_tls net(plain, {server});
  co_return co_await visit(net);
}
// What `main` prints for it.
std::string printed(made_up_network& net,
                    dns::tls_server server = {.address = there, .name = "dns.example"}) {
  try {
    return net::run(net, [&](auto& plain) { return visit_in_private(plain, server); });
  } catch (const vtr::failure& e) {
    CHECK(dns::no_private_names(e));
    return e.what();
  }
}
constexpr std::string_view sorry = "names could not be looked up in private: ";

dns::server_list_error refusal(made_up_network& net, std::span<const dns::tls_server> servers) {
  try {
    dns::over_tls made(net, servers);
  } catch (const invalid_argument& e) {
    CHECK(!dns::no_private_names(e));
    for (const auto& each : errors_of(dns::server_list_error{}).entries)
      if (e.is(each.code))
        return each.code;
  }
  CHECK(false);
  return {};
}

} // namespace

TEST_CASE("over_tls: a program finds its names on one kept connection, and asks nobody in the "
          "clear") {
  lab on;
  const auto twice = [&](auto& plain) -> task<void> {
    return [](auto& below) -> task<void> {
      dns::over_tls net(below, {{.address = there, .name = "dns.example"}});
      const time::instant begin = net.loop().now();
      CHECK_EQ(co_await visit(net), "open");
      auto names = net.resolver();
      const auto other = co_await names.resolve("nobody.example", dns::family::ipv4);
      CHECK(other.code == dns::status::no_such_name);
      CHECK_EQ(co_await visit(net), "open");
      CHECK(net.loop().now() - begin < 1_s);
      CHECK_EQ(net.why(), "");
    }(plain);
  };
  net::run(on.net, twice);
  CHECK_EQ(on.names.connections(), 1u);
  REQUIRE(on.names.asked().size() == 3u); // each kind of address of the shop, once, and nobody's
  CHECK_EQ(on.names.asked()[0], "shop.example");
  CHECK_EQ(on.names.asked()[2], "nobody.example");
}

TEST_CASE("over_tls: a failure that reaches main through web::client says why no name server "
          "could be asked") {
  struct one {
    void (*breaks)(private_server&);
    std::string_view says;
  };
  const one ways[] = {
      {[](private_server& it) { it.certificate_of("other.example"); },
       "the name server's certificate is for another name"},
      {[](private_server& it) { it.certificate_until(-1); },
       "the name server's certificate has expired"},
      {[](private_server& it) { it.certificate_until(95); },
       "the name server's certificate is not valid yet, by this machine's clock"},
      {[](private_server& it) { (void)it.makes_its_own(); },
       "the name server's certificate is from nobody that is trusted here"},
      {[](private_server& it) { it.silent(); },
       "the name server cannot be reached, or does not answer"},
      {[](private_server& it) { it.talks_nonsense(); }, "what answers there is no name server"},
  };
  for (const one& way : ways) {
    lab on;
    way.breaks(on.names);
    CHECK_EQ(printed(on.net), std::string(sorry) + std::string(way.says));
    CHECK_EQ(on.shop.requests().size(), 0u);
  }
}

TEST_CASE("over_tls: a machine without a server there, one that hangs up and one that speaks no "
          "TLS are told apart") {
  {
    lab on;
    CHECK_EQ(printed(on.net, {.address = "192.0.2.54", .name = "dns.example"}),
             std::string(sorry) + "the name server cannot be reached, or does not answer");
  }
  {
    lab on;
    net::testing::server echo(on.net, "192.0.2.55", 853,
                              {net::testing::step::says("220 mail\r\n")});
    CHECK_EQ(printed(on.net, {.address = "192.0.2.55", .name = "dns.example"}),
             std::string(sorry) + "what answers there does not speak TLS 1.3");
  }
  {
    lab on;
    net::testing::server shy(on.net, "192.0.2.56", 853, {net::testing::step::hangs_up()});
    CHECK_EQ(printed(on.net, {.address = "192.0.2.56", .name = "dns.example"}),
             std::string(sorry) + "the name server broke off the secure connection");
  }
}

TEST_CASE("over_tls: a web server that is down, and a name server that cannot say, are no lack of "
          "privacy") {
  lab on;
  on.shop.refuse_connections();
  const auto go = [](auto& plain) { return visit_in_private(plain); };
  net::testing::expect_failure(on.net, go, web::error::nobody_answers);
  on.names.fails();
  net::testing::expect_failure(on.net, go, web::error::names_failed);
}

TEST_CASE("over_tls: a certificate that a server made itself is taken when the program names it, "
          "and no other is") {
  lab on;
  const auto own = on.names.makes_its_own();
  CHECK_EQ(printed(on.net, {.address = there, .exactly = std::span(own)}), "open");
  const auto another = on.names.makes_its_own();
  on.names.certificate_until(61);
  CHECK(on.names.makes_its_own() != another); // the same key and name, a day later
  CHECK_EQ(printed(on.net, {.address = there, .exactly = std::span(another)}),
           std::string(sorry) +
               "the name server's certificate is not the one that is expected of it");
}

TEST_CASE("over_tls: tls::connect and ntp::ask say why, too") {
  lab on;
  on.names.certificate_of("other.example");
  const auto with = [&](auto what) {
    return [what](auto& plain) -> task<void> {
      return [](auto& below, auto does) -> task<void> {
        dns::over_tls net(below, {{.address = there, .name = "dns.example"}});
        co_await does(net);
      }(plain, what);
    };
  };
  net::testing::expect_failure(on.net, with([](auto& net) -> task<void> {
                                 (void)co_await tls::connect(net, "shop.example", 443);
                               }),
                               privacy_error::other_name);
  net::testing::expect_failure(
      on.net, with([](auto& net) -> task<void> { (void)co_await ntp::ask(net, "time.example"); }),
      privacy_error::other_name);
}

TEST_CASE("over_tls: with a clock that was never set nothing is sent, and the next lookup after it "
          "is set works at once") {
  lab on;
  on.net.set_date(1970, 1, 1);
  const auto go = [&](auto& plain) -> task<void> {
    return [](auto& below, lab& it) -> task<void> {
      dns::over_tls net(below, {{.address = there, .name = "dns.example"}});
      auto names = net.resolver();
      const auto early = co_await names.resolve("shop.example", dns::family::ipv4);
      CHECK(early.code == dns::status::server_failure);
      CHECK(net.why().ends_with("this machine's clock is not set, so the name server's certificate "
                                "cannot be checked"));
      CHECK_EQ(it.names.connections(), 0u);
      // An address is no name.
      const auto address = co_await names.resolve("192.0.2.9", dns::family::ipv4);
      CHECK(address.code == dns::status::ok);
      it.net.set_date(2026, 7, 1);
      const auto late = co_await names.resolve("shop.example", dns::family::ipv4);
      CHECK(late.code == dns::status::ok);
      CHECK_EQ(net.why(), "");
    }(plain, on);
  };
  net::run(on.net, go);
}

TEST_CASE("over_tls: the second server is asked when the first cannot be, and its answer is the "
          "end of the trouble") {
  lab on;
  private_server second(on.net, "2001:db8::53", "dns.example");
  on.names.certificate_until(-1);
  const auto go = [](auto& plain) -> task<void> {
    return [](auto& below) -> task<void> {
      dns::over_tls net(below, {{.address = there, .name = "dns.example"},
                                {.address = "2001:db8::53", .name = "dns.example"}});
      CHECK_EQ(co_await visit(net), "open");
      CHECK_EQ(net.why(), "");
    }(plain);
  };
  net::run(on.net, go);
  CHECK(second.asked().size() >= 2u);
  CHECK_EQ(on.names.asked().size(), 0u);
}

TEST_CASE("over_tls: names under .local and localhost are asked of nobody") {
  lab on;
  const auto go = [](auto& plain) -> task<void> {
    return [](auto& below) -> task<void> {
      dns::over_tls net(below, {{.address = there, .name = "dns.example"}});
      auto names = net.resolver();
      const auto printer = co_await names.resolve("printer.local", dns::family::ipv4);
      CHECK(printer.code == dns::status::local_name);
      const auto here = co_await names.resolve("localhost", dns::family::ipv6);
      CHECK(here.code == dns::status::ok);
    }(plain);
  };
  net::run(on.net, go);
  CHECK_EQ(on.names.connections(), 0u);
}

TEST_CASE("over_tls: flush() ends the connection, and the next name begins another") {
  lab on;
  const auto go = [&](auto& plain) -> task<void> {
    return [](auto& below, lab& it) -> task<void> {
      dns::over_tls net(below, {{.address = there, .name = "dns.example"}});
      CHECK_EQ(co_await visit(net), "open");
      net.flush();
      (void)co_await net.loop().sleep_for(1_s);
      CHECK_EQ(it.names.open(), 0u);
      CHECK_EQ(co_await visit(net), "open");
    }(plain, on);
  };
  net::run(on.net, go);
  CHECK_EQ(on.names.connections(), 2u);
  CHECK_EQ(on.names.asked().size(), 4u); // what was remembered is forgotten too
}

TEST_CASE("over_tls: a wrong list of servers is refused when it is given, by its first fault") {
  made_up_network net;
  using enum dns::server_list_error;
  const dns::tls_server good{.address = there, .name = "dns.example"};
  const dns::tls_server swapped[] = {{.address = "dns.example", .name = there}};
  CHECK(refusal(net, swapped) == bad_address);
  const dns::tls_server all[] = {{.address = "0.0.0.0", .name = "dns.example"}};
  CHECK(refusal(net, all) == bad_address);
  const dns::tls_server no_address[] = {{.address = "", .name = "dns.example"}};
  CHECK(refusal(net, no_address) == bad_address);
  const dns::tls_server nameless[] = {{.address = there}};
  CHECK(refusal(net, nameless) == bad_name);
  const dns::tls_server in_the_clear[] = {{.address = there, .name = "dns.example", .port = 53}};
  CHECK(refusal(net, in_the_clear) == port_53);
  const dns::tls_server same[] = {good, good};
  CHECK(refusal(net, same) == twice);
  CHECK(refusal(net, {}) == how_many);
  const dns::tls_server four[] = {good, good, good, good};
  CHECK(refusal(net, four) == how_many);
}

// made_up_network, as a machine without a clock and a list of authorities is. In no unnamed
// namespace: GCC warns of the frames in tls-connect's headers that would have it.
class bare_network {
public:
  using endpoint_type = made_up_network::endpoint_type;
  using stream_type = made_up_network::stream_type;
  using listener_type = made_up_network::listener_type;
  using socket_type = made_up_network::socket_type;
  using resolver_type = made_up_network::resolver_type;
  explicit bare_network(made_up_network& on) noexcept : on_(&on) {}
  exec::executor& loop() noexcept { return on_->loop(); }
  auto connect(io::ipv6_endpoint to, io::cancel_token stop = {}) { return on_->connect(to, stop); }
  auto listen(const io::ipv6_endpoint& at) { return on_->listen(at); }
  auto bind(const io::ipv6_endpoint& at) { return on_->bind(at); }
  auto& entropy() noexcept { return on_->entropy(); }
  auto resolver() noexcept { return on_->resolver(); }
  bool poll() noexcept { return on_->poll(); }
  void wait(time::instant until) noexcept { on_->wait(until); }
  std::optional<net::connect_error> trouble() const noexcept { return trouble_now; }
  std::optional<net::connect_error> trouble_now;

private:
  made_up_network* on_;
};

// Its sockets hold as much as is asked for, and it says what that was. In no unnamed namespace
// for the same reason.
struct holding_network : bare_network {
  using bare_network::bare_network;
  const socket_type* asked_for = nullptr;
  std::size_t bytes = 0;
  std::string_view hold_datagrams(socket_type& on, std::size_t most,
                                  std::span<char> room) noexcept {
    asked_for = &on;
    bytes = most;
    return {room.data(), room.size()};
  }
};

namespace {

// A system's resolver with one name in its hosts file.
struct hosts_reader {
  std::optional<dns::result> known_here(const dns::host_text& host, std::uint16_t type) {
    if (host.view() != "printer.office")
      return std::nullopt;
    dns::result found{.code = dns::status::no_data};
    found.type = type;
    if (type == dns::type_a) {
      found.code = dns::status::ok;
      found.count = 1;
      found.addresses[0] = {std::byte{192}, std::byte{0}, std::byte{2}, std::byte{77}};
    }
    return found;
  }
};
struct with_hosts : bare_network {
  using resolver_type = hosts_reader;
  using bare_network::bare_network;
  hosts_reader resolver() noexcept { return {}; }
};

// Counts how often somebody asks what the processor has.
struct asked_network : bare_network {
  using bare_network::bare_network;
  mutable int asked = 0;
  [[nodiscard]] crypto::cpu_features crypto_features() const noexcept {
    ++asked;
    return {};
  }
};
template <class Network>
concept says_processor = requires(const Network& net) { net.crypto_features(); };

template <class Network>
concept holds_datagrams = requires(Network& net, typename Network::socket_type& on) {
  net.hold_datagrams(on, 1, std::span<char>{});
};

template <class Network>
concept talks = requires(Network& net) {
  net.tell("x");
  net.ctrl_c();
  net.neighborhood();
};
template <class Network>
concept knows_trouble = requires(const Network& net) { net.trouble(); };

} // namespace

TEST_CASE("over_tls: a machine without a clock and authorities is given both, the time by a server "
          "that is named by its address") {
  lab on;
  ntp::testing::time_server noon(on.net, "192.0.2.123");
  bare_network bare(on.net);
  const auto roots = on.net.authorities();
  const auto refused = [&](dns::over_tls_options how, dns::tls_server server) {
    try {
      dns::over_tls net(bare, {server}, how);
    } catch (const state_conflict& e) {
      return std::string(e.is(tls::connect_error::no_clock)         ? "no clock"
                         : e.is(tls::connect_error::no_authorities) ? "no authorities"
                                                                    : "?");
    }
    return std::string("fine");
  };
  const dns::tls_server server{.address = there, .name = "dns.example"};
  tls::testing::standing_clock clock;
  CHECK_EQ(refused({}, server), "no authorities");
  CHECK_EQ(refused({.authorities = roots}, server), "no clock");
  CHECK_EQ(refused({.clock = clock}, server), "no authorities");
  CHECK_EQ(refused({.authorities = roots, .clock = clock}, server), "fine");
  CHECK_EQ(refused({.clock = clock}, {.address = there, .exactly = roots.certificates()[0].der}),
           "fine");

  const auto device = [&](auto& plain) -> task<void> {
    return [](auto& below, const x509::certificate_list& whom) -> task<void> {
      const auto told = co_await ntp::ask(below, "192.0.2.123");
      net::told_time time(told, below.loop());
      dns::over_tls net(below, {{.address = there, .name = "dns.example"}},
                        {.authorities = whom, .clock = time});
      web::client web(net, {.authorities = whom, .clock = time});
      auto page = co_await web.get("https://shop.example/", {.within = 5_s});
      CHECK_EQ(co_await page.text(), "open");
    }(plain, roots);
  };
  net::run(bare, device);
}

TEST_CASE(
    "over_tls: a name of this machine's hosts file is answered from there, and the server does "
    "not hear of it") {
  lab on;
  with_hosts plain(on.net);
  const auto roots = on.net.authorities();
  auto& clock = on.net.wall_clock();
  const auto go = [&](auto& given) -> task<void> {
    return [](auto& below, const auto& whom, auto& now) -> task<void> {
      dns::over_tls net(below, {{.address = there, .name = "dns.example"}},
                        {.authorities = whom, .clock = now});
      auto names = net.resolver();
      const auto known = co_await names.resolve("printer.office", dns::family::ipv4);
      REQUIRE(known.code == dns::status::ok);
      CHECK_EQ(known.v4(0).value, 0xc000024du);
      const auto other = co_await names.resolve("shop.example", dns::family::ipv4);
      CHECK(other.code == dns::status::ok);
    }(given, roots, clock);
  };
  net::run(plain, go);
  REQUIRE(on.names.asked().size() == 1u);
  CHECK_EQ(on.names.asked()[0], "shop.example");
}

TEST_CASE(
    "over_tls: a cable that is out is told as that, and that the machine knows no name server "
    "is no trouble") {
  lab on;
  bare_network bare(on.net);
  const auto roots = on.net.authorities();
  tls::testing::standing_clock clock;
  dns::over_tls net(bare, {{.address = there, .name = "dns.example"}},
                    {.authorities = roots, .clock = clock});
  bare.trouble_now = net::connect_error::no_name_server;
  CHECK(!net.trouble());
  bare.trouble_now = net::connect_error::no_cable;
  CHECK(net.trouble() == net::connect_error::no_cable);
}

TEST_CASE("over_tls: its connections, and those of a program on it, ask the network below what the "
          "processor has for AES") {
  lab on;
  asked_network below(on.net);
  const auto roots = on.net.authorities();
  auto& clock = on.net.wall_clock();
  const auto go = [&](auto& plain) -> task<void> {
    return [](auto& under, const auto& whom, auto& now) -> task<void> {
      dns::over_tls net(under, {{.address = there, .name = "dns.example"}},
                        {.authorities = whom, .clock = now});
      auto names = net.resolver();
      const auto found = co_await names.resolve("shop.example", dns::family::ipv4);
      CHECK(found.code == dns::status::ok);
      CHECK_EQ(under.asked, 1); // for the name server
      web::client web(net, {.authorities = whom, .clock = now});
      auto page = co_await web.get("https://shop.example/", {.within = 5_s});
      CHECK_EQ(co_await page.text(), "open");
      CHECK_EQ(under.asked, 2); // and for the shop
    }(plain, roots, clock);
  };
  net::run(below, go);
}

TEST_CASE("over_tls: a server's socket on it holds the datagrams that the network below is asked "
          "to hold") {
  lab on;
  holding_network below(on.net);
  const auto roots = on.net.authorities();
  dns::over_tls net(below, {{.address = there, .name = "dns.example"}},
                    {.authorities = roots, .clock = on.net.wall_clock()});
  auto socket = net.bind({io::ipv6_address{}, 0});
  std::array<char, 3> room{'f', 'e', 'w'};
  CHECK_EQ(net.hold_datagrams(socket, 5000, room), "few");
  CHECK(below.asked_for == &socket);
  CHECK_EQ(below.bytes, 5000u);
  CHECK(!holds_datagrams<dns::over_tls<bare_network>>);
}

TEST_CASE("over_tls: it has what the network below has, and no more") {
  using plain = made_up_network;
  using all = dns::over_tls<plain>;
  using bare = dns::over_tls<bare_network>;
  CHECK(net::network<all>);
  CHECK(net::network<bare>);
  CHECK((tls::knows_authorities<all> && !tls::knows_authorities<bare>));
  CHECK((tls::knows_time<all> && !tls::knows_time<bare>));
  CHECK((sync::wakeable<all> && !sync::wakeable<bare>));
  CHECK((web::detail::keeps_secrets<all> && !web::detail::keeps_secrets<bare>));
  CHECK((says_processor<all> && !says_processor<bare>));
  CHECK((talks<all> && !talks<bare>));
  CHECK((knows_trouble<bare> && !knows_trouble<all>));
}

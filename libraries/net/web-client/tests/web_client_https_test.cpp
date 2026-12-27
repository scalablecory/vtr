// web::client over https: whom it believes, what it says of the others, and how it ends.
#include "world.hpp"
#include <memory>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>

using namespace fixture;

namespace {
constexpr world::act ask_securely = [](world& on, test_client& web) -> task<std::string> {
  on.address = on.secure_at("/", on.host.empty() ? "server.test" : on.host);
  return world::ask(on, web);
};
std::string securely(world& w, std::string host = "server.test") {
  w.host = std::move(host);
  return w.run(ask_securely);
}

// A network without a list of authorities and without the time, as a board's is.
struct bare_network : net::system_network {
  void authorities() = delete;
  void wall_clock() = delete;
};

task<std::string> try_it(auto web, std::string_view address) {
  try {
    (void)co_await web->get(address);
  } catch (const vtr::failure& e) {
    co_return told(e);
  }
  co_return "a page";
}
} // namespace

TEST_CASE("web client: a page over https, and a goodbye after it") {
  world w;
  CHECK_EQ(securely(w), "200 OK: hello");
  REQUIRE(w.heard.size() == 1);
  CHECK_EQ(w.heard[0],
           "GET / HTTP/1.1\r\nHost: server.test:" + std::to_string(w.secure_port) + "\r\n\r\n");
  CHECK_EQ(w.goodbyes, 1);
  // The connection is kept, and the next request goes over it.
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    on.address = on.secure_at("/");
    const std::string first = co_await world::ask(on, web);
    const std::string second = co_await world::ask(on, web);
    co_return first + ", " + second;
  }),
           "200 OK: hello, 200 OK: hello");
  CHECK_EQ(w.connections, 1);
  CHECK_EQ(w.goodbyes, 1); // when the client goes
}

TEST_CASE("web client: a certificate that is not good is told, and nothing is asked") {
  world w;
  const auto refused = [&](std::string_view why) {
    CHECK_EQ(securely(w), why);
    CHECK(w.heard.empty());
    CHECK_EQ(w.host, "server.test");
  };
  w.theirs.clock.ms = 1'830'000'000'000; // after its dates
  refused("authentication_failure: its certificate has expired");
  w.theirs.clock.ms = 1'750'000'000'000; // before them
  refused("authentication_failure: its certificate is not valid yet");
  w.theirs.clock.ms = 5'000;
  refused("state_conflict: this machine's clock is not set, so no certificate can be checked");
  w.theirs.clock = {};
  w.trusts = false;
  refused("authentication_failure: its certificate is from nobody that is trusted here");
  w.trusts = true;
  // A system that distrusts it, though somebody that it trusts has signed it.
  struct system : x509::system_trust {
    [[nodiscard]] bool distrusts(const x509::certificate&) const noexcept override { return true; }
  };
  x509::certificate_list list;
  REQUIRE(list.add(w.theirs.authorities()[0].der).has_value());
  list.keep(std::make_unique<system>());
  w.list = &list;
  refused("authentication_failure: its certificate, or one that vouches for it, is on this "
          "system's list of those not to trust");
  w.list = nullptr;
  CHECK_EQ(securely(w, "lab.example"),
           "authentication_failure: its certificate is for another name");
  CHECK(w.heard.empty());
  CHECK_EQ(w.host, "lab.example");
}

TEST_CASE("web client: the one certificate that it is told is accepted, and no other") {
  world w;
  const auto theirs = w.theirs.who().chain;
  const auto page = [&](tls::exact_certificate exactly) {
    w.exactly = exactly;
    return securely(w);
  };
  w.trusts = false; // no authority vouches for it
  CHECK_EQ(page(theirs[0]), "200 OK: hello");
  CHECK_EQ(page(std::span<const std::byte>()),
           "authentication_failure: its certificate is not the one that is expected of it");
  w.trusts = true;
  CHECK_EQ(page(theirs[0].first(theirs[0].size() - 1)),
           "authentication_failure: its certificate is not the one that is expected of it");
}

TEST_CASE("web client: one that is told a certificate asks nobody over http") {
  world w;
  const auto theirs = w.theirs.who().chain;
  w.exactly = theirs[0];
  constexpr std::string_view refused =
      "invalid_argument: over http:// a server shows no certificate, and this client accepts one "
      "alone: ask by https://";
  CHECK_EQ(w.ask_for("/"), refused);
  CHECK(w.asked.empty());
  CHECK(w.heard.empty());
  // A redirect that leads there is not followed.
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    on.answer = [to = on.at("/to", "server.test")](const std::string&) { return moved(302, to); };
    on.address = on.secure_at("/from");
    return world::ask(on, web);
  }),
           "protocol_failure: it redirects from https to http, which is not followed");
  CHECK_EQ(w.heard.size(), 1u);
  w.exactly = {};
  w.answer = [](const std::string&) { return ok("hello"); };
  CHECK_EQ(w.ask_for("/"), "200 OK: hello");
}

TEST_CASE("web client: https to a door that speaks http, and an answer that is cut off") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    on.answer = [](const std::string&) { return ok("hello"); };
    on.address = "https" + on.at("/", "server.test").substr(4);
    on.options.within = time::milliseconds(200);
    return world::ask(on, web);
  }),
           "connection_failure: it took too long"); // it waits for the end of a head
  w.options = {};
  // Without its goodbye an answer that ends with the connection is no whole one.
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\n\r\nhello", then::hangs_up};
  };
  CHECK_EQ(securely(w), "connection_failure: it hung up before its answer was whole");
}

TEST_CASE("web client: what a bare network lacks has to be given for https") {
  bare_network net;
  tls::testing::test_credentials theirs;
  using bare_client = decltype(web::client(net));
  static_assert(
      std::is_same_v<bare_client,
                     web::client<bare_network, net::system_network::resolver_type, false>>);
  bare_client plain(net);
  constexpr std::string_view address = "https://[::1]:1/";
  CHECK_EQ(net::run(net, [&](auto&) { return try_it(&plain, address); }),
           "state_conflict: https needs the authorities to trust: this network knows none, and the "
           "client's option `authorities` was not given");
  CHECK_EQ(net::run(net, [&](auto&) { return try_it(&plain, "http://[::1]:1/"); }),
           "connection_failure: nobody answers there");
  web::client given(net, {.authorities = theirs.authorities(), .clock = theirs.clock});
  CHECK_EQ(net::run(net, [&](auto&) { return try_it(&given, address); }),
           "connection_failure: nobody answers there");
  // Options that have a name are options, and no resolver.
  web::client_options named{.authorities = theirs.authorities()};
  web::client same(net, named);
  static_assert(std::is_same_v<decltype(same), decltype(given)>);
}

// web::testing::server, network-testing's web server, with the client that it is made for: what it
// answers, what it saw, and each of the ways in which it fails.
#include <array>
#include <optional>
#include <string>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::expect_failure;
using net::testing::made_up_network;
using net::testing::step;

namespace {

// The answer to one request, as "200 OK: hello".
task<std::string> request(auto& net, std::string_view method, std::string_view address,
                          std::string_view body, time::duration within = 5_s) {
  web::client web(net);
  auto answer = co_await web.request(method, address, body, {.within = within});
  std::string out(answer.reason());
  out += ": ";
  out += co_await answer.text();
  co_return out;
}
std::string got(made_up_network& net, std::string_view address, std::string_view method = "GET",
                std::string_view body = "") {
  return net::run(net, [&](auto& on) { return request(on, method, address, body); });
}
constexpr auto ask = [](auto& net) { return request(net, "GET", "https://lab.example/", ""); };

// Asks with another list of authorities than the network's own.
task<std::string> ask_trusting(auto& net, const x509::certificate_list& whom) {
  web::client web(net, {.authorities = whom});
  auto answer = co_await web.get("https://lab.example/");
  co_return std::string(co_await answer.text());
}

task<void> say(auto& stream, std::string text) {
  auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
  out.set_region(0, static_cast<std::uint32_t>(text.size()));
  (void)co_await stream.write(std::move(out), {}, io::write_option::flush);
}

// All that http://lab.example sends for `text`, until it is silent for a minute.
task<std::string> bytes_for(auto& net, std::string text) {
  auto names = net.resolver();
  auto stream = co_await net::connect(net, names, "lab.example", 80);
  co_await say(stream, text);
  std::string all;
  while (true) {
    std::string part(100, '\0');
    const auto got = co_await io::within(net.loop(), 1_min, [&](io::cancel_token stop) {
      return stream.read(lease::borrow(std::as_writable_bytes(std::span(part))), stop);
    });
    if (!got.status || *got.status == 0)
      co_return all;
    all.append(part, 0, *got.status);
  }
}

} // namespace

TEST_CASE("web testing server: it answers by path, whatever the method, and 404 to others") {
  made_up_network net;
  web::testing::server lab(net, "https://lab.example");
  lab.answer("/", "hello");
  lab.answer("/next", "all");
  lab.answer("/next?from=Utrecht", "Leiden");
  CHECK_EQ(got(net, "https://lab.example/"), "200 OK: hello");
  CHECK_EQ(got(net, "https://lab.example/next?from=Utrecht"), "200 OK: Leiden");
  CHECK_EQ(got(net, "https://lab.example/next?from=Delft"), "200 OK: all");
  CHECK_EQ(got(net, "https://lab.example/nex"), "404 Not Found: ");
  CHECK_EQ(got(net, "https://lab.example/next", "POST", "x"), "200 OK: all");
  lab.answer("/", "no", 503); // takes the place of the first
  CHECK_EQ(got(net, "https://lab.example/"), "503 Service Unavailable: no");
}

TEST_CASE("web testing server: an answer has fields, and none has a body that it must not have") {
  made_up_network net;
  web::testing::server lab(net, "http://lab.example");
  lab.answer("/old", {.status = 301, .fields = {"Location: /new"}, .body = "moved"});
  lab.answer("/new", "here");
  lab.answer("/nothing", "", 204);
  CHECK_EQ(got(net, "http://lab.example/old"), "200 OK: here");
  CHECK_EQ(got(net, "http://lab.example/new", "HEAD"), "200 OK: ");
  CHECK_EQ(got(net, "http://lab.example/nothing"), "204 No Content: ");
  // To the byte: the client would pass over what is too much.
  const auto sent = [&](std::string text) {
    return net::run(net, [&](auto& on) { return bytes_for(on, text); });
  };
  CHECK_EQ(sent("HEAD /new HTTP/1.1\r\n\r\n"), "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n");
  CHECK_EQ(sent("GET /nothing HTTP/1.1\r\n\r\n"), "HTTP/1.1 204 No Content\r\n\r\n");
}

TEST_CASE("web testing server: it has seen every request, whole") {
  made_up_network net;
  web::testing::server lab(net, "http://lab.example:8080");
  lab.answer("/fridges/3", "");
  CHECK_EQ(lab.requests().size(), 0u);
  const std::string report(20'000, 'r');
  (void)got(net, "http://lab.example:8080/fridges/3?now", "POST", report);
  (void)got(net, "http://lab.example:8080/other", "DELETE");
  const auto seen = lab.requests();
  REQUIRE(seen.size() == 2);
  CHECK_EQ(seen[0].method, "POST");
  CHECK_EQ(seen[0].target, "/fridges/3?now");
  CHECK(seen[0].head.contains("\r\nHost: lab.example:8080\r\n"));
  CHECK(seen[0].head.ends_with("\r\n\r\n"));
  CHECK_EQ(seen[0].body.size(), report.size());
  CHECK_EQ(seen[1].method, "DELETE");
  CHECK_EQ(seen[1].body, "");
  CHECK_EQ(lab.requests("/fridges/3"), 1u);
  CHECK_EQ(lab.requests("/fridges/3?now"), 1u);
  CHECK_EQ(lab.requests("/fridges"), 0u);
}

TEST_CASE("web testing server: a client's kept connection is answered again") {
  made_up_network net;
  web::testing::server lab(net, "http://lab.example");
  lab.answer("/", "hello");
  const auto twice = [](auto& on) -> task<bool> {
    web::client web(on);
    for (int each = 0; each < 2; ++each) {
      auto answer = co_await web.get("http://lab.example/");
      const auto text = co_await answer.text();
      if (text != "hello")
        co_return false;
    }
    co_return true;
  };
  CHECK(net::run(net, twice));
  CHECK_EQ(lab.requests("/"), 2u);
}

TEST_CASE("web testing server: each way to fail is the failure that it says") {
  made_up_network net;
  web::testing::server lab(net, "https://lab.example");
  lab.answer("/", "hello");
  const auto fails_with = [&](web::error why) {
    expect_failure(net, ask, why);
    lab.works_again();
    return got(net, "https://lab.example/") == "200 OK: hello";
  };
  lab.certificate_expired();
  CHECK(fails_with(web::error::certificate_expired));
  lab.certificate_of("other.example");
  CHECK(fails_with(web::error::certificate_for_another_name));
  lab.certificate_not_trusted();
  CHECK(fails_with(web::error::certificate_from_nobody));
  lab.refuse_connections();
  CHECK(fails_with(web::error::nobody_answers));
  lab.hang_after(0);
  CHECK(fails_with(web::error::timed_out));
  lab.hang_after(40); // in its body
  CHECK(fails_with(web::error::timed_out));
  lab.hang_up_after(0);
  CHECK(fails_with(web::error::cut_off));
  lab.hang_up_after(40);
  CHECK(fails_with(web::error::cut_off));
  lab.drip(1_s); // its head alone takes longer than the program waits
  CHECK(fails_with(web::error::timed_out));
}

namespace {
// A network that knows what is wrong with its machine.
struct troubled_network : made_up_network {
  std::optional<net::connect_error> told;
  [[nodiscard]] std::optional<net::connect_error> trouble() const noexcept { return told; }
};
} // namespace

TEST_CASE("web client: the machine's own trouble is named in place of a server that is silent") {
  troubled_network net;
  web::testing::server lab(net, "https://lab.example");
  web::testing::server plain(net, "http://lab.example");
  const auto ask_plain = [](auto& on) { return request(on, "GET", "http://lab.example/", ""); };
  lab.answer("/", "hello");
  plain.answer("/", "hello");
  plain.plays("/torn", {step::says("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n")});
  for (const auto& [told, why] :
       {std::pair{net::connect_error::no_cable, web::error::no_cable},
        std::pair{net::connect_error::no_address, web::error::no_address},
        std::pair{net::connect_error::not_running, web::error::not_running}}) {
    net.told = told;
    for (const std::size_t at : {std::size_t{0}, std::size_t{40}}) { // its head, its body
      lab.hang_after(at);
      expect_failure(net, ask, why);
      lab.works_again();
      plain.hang_up_after(at);
      expect_failure(net, ask_plain, why);
      plain.works_again();
    }
    // A POST that a server may have got says that, and one that nobody got what is wrong here.
    const auto post = [](auto& on) { return request(on, "POST", "https://lab.example/", "x"); };
    lab.hang_after(0);
    expect_failure(net, post, web::error::timed_out);
    lab.hang_up_after(0);
    expect_failure(net, post, web::error::maybe_done);
    lab.refuse_connections();
    expect_failure(net, ask, why);
    expect_failure(net, post, why);
    lab.works_again();
    lab.certificate_expired(); // a server that answered is to blame itself
    expect_failure(net, ask, web::error::certificate_expired);
    lab.works_again();
    expect_failure( // and so is one whose body makes no sense
        net, [](auto& on) { return request(on, "GET", "http://lab.example/torn", ""); },
        web::error::not_http);
  }
  net.told = net::connect_error::no_name_server;
  net.names_silent();
  expect_failure(
      net, [](auto& on) { return request(on, "GET", "https://lab.example/", "", 1_min); },
      web::error::no_name_server);
  net.names_silent(false);
  lab.hang_after(0);
  expect_failure(net, ask, web::error::timed_out);
}

namespace {
// Counts how often somebody asks what the processor has.
struct asked_network : made_up_network {
  mutable int asked = 0;
  [[nodiscard]] crypto::cpu_features crypto_features() const noexcept {
    ++asked;
    return made_up_network::crypto_features();
  }
};
} // namespace

TEST_CASE("web client: an https connection asks the network what the processor has for AES") {
  asked_network net;
  web::testing::server lab(net, "https://lab.example"), plain(net, "http://plain.example");
  lab.answer("/", "hello");
  plain.answer("/", "hello");
  CHECK_EQ(net::run(net, [](auto& on) { return request(on, "GET", "http://plain.example/", ""); }),
           "200 OK: hello");
  CHECK_EQ(net.asked, 0);
  CHECK_EQ(net::run(net, ask), "200 OK: hello");
  CHECK_EQ(net.asked, 1); // tls_connect_test: the ciphers then get what it says
}

TEST_CASE("web testing server: what drips arrives in the end") {
  made_up_network net;
  web::testing::server lab(net, "https://lab.example");
  lab.answer("/", "hello");
  lab.drip(100_ms);
  const auto before = net.loop().now();
  CHECK_EQ(got(net, "https://lab.example/"), "200 OK: hello");
  CHECK(net.loop().now() - before > 4_s); // 43 bytes
}

TEST_CASE("web testing server: a path that plays steps, over TLS too") {
  made_up_network net;
  web::testing::server lab(net, "https://lab.example");
  lab.plays("/", {step::says("what?\r\n\r\n")});
  expect_failure(net, ask, web::error::not_http);
  lab.plays("/", {step::says("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhe"), step::waits(2_s),
                  step::says("llo")});
  CHECK_EQ(got(net, "https://lab.example/"), "200 OK: hello");
  lab.plays("/", {step::says("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhe"), step::resets()});
  expect_failure(net, ask, web::error::cut_off);
  lab.plays("/", {step::unplugs(), step::says("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"),
                  step::waits(3_s), step::plugs_in()});
  CHECK_EQ(got(net, "https://lab.example/"), "200 OK: ok");
}

TEST_CASE("web testing server: its certificate is good on every date, and for this network alone") {
  made_up_network net;
  web::testing::server lab(net, "https://lab.example");
  lab.answer("/", "hello");
  for (const int year : {2036, 2049, 2050, 2120}) {
    net.set_date(year, 12, 31);
    CHECK_EQ(got(net, "https://lab.example/"), "200 OK: hello");
  }
  net.set_date(1970, 1, 1); // as on a machine that lost its time
  expect_failure(net, ask, web::error::clock_not_set);
  net.set_date(2036, 12, 31);
  const auto trusting = [&](const x509::certificate_list& whom) {
    return [&whom](auto& on) { return ask_trusting(on, whom); };
  };
  const auto own = net.authorities();
  CHECK_EQ(net::run(net, trusting(own)), "hello");
  made_up_network other({.seed = 2});
  const auto others = other.authorities();
  expect_failure(net, trusting(others), web::error::certificate_from_nobody);
}

TEST_CASE("web testing server: an origin has a port or an address, or is refused") {
  made_up_network net;
  web::testing::server ported(net, "https://lab.example:8443/");
  web::testing::server four(net, "https://203.0.113.7");
  web::testing::server six(net, "https://[2001:db8:7::7]:444");
  ported.answer("/", "a port");
  four.answer("/", "an address");
  six.answer("/", "a long one");
  CHECK_EQ(got(net, "https://lab.example:8443/"), "200 OK: a port");
  CHECK_EQ(got(net, "https://203.0.113.7/"), "200 OK: an address");
  CHECK_EQ(got(net, "https://[2001:db8:7::7]:444/"), "200 OK: a long one");
  for (const char* bad :
       {"", "lab.example", "ftp://lab.example", "https://",
        "https://lab.example:", "https://lab.example:0", "https://lab.example:65536",
        "https://lab.example:80x", "https://lab.example/path", "https://[::7"}) {
    std::string taken = bad;
    try {
      web::testing::server none(net, bad);
    } catch (const invalid_argument&) {
      taken = "none";
    }
    CHECK_EQ(taken, "none");
  }
}

TEST_CASE("web testing server: a program that is stuck is told what the server is at") {
  const auto [stuck, text] = testing::panics_with([] {
    made_up_network net;
    web::testing::server lab(net, "http://lab.example");
    net::run(net, [](auto& on) -> task<void> {
      auto names = on.resolver();
      auto stream = co_await net::connect(on, names, "lab.example", 80);
      std::array<std::byte, 9> room;
      (void)co_await stream.read(lease::borrow(room));
    });
  });
  CHECK(stuck);
  CHECK(text.contains(": lab.example:80 has a connection, heard 0 bytes, and waits for a "
                      "request. "));
}

TEST_CASE("web testing server: a server that hangs says nothing more") {
  made_up_network net;
  web::testing::server lab(net, "http://lab.example");
  lab.answer("/", "hello");
  const auto two_requests = [](auto& on) {
    return bytes_for(on, "GET / HTTP/1.1\r\n\r\nGET / HTTP/1.1\r\n\r\n");
  };
  const std::string one = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
  CHECK_EQ(net::run(net, two_requests), one + one);
  lab.hang_after(7);
  CHECK_EQ(net::run(net, two_requests), "HTTP/1.");
}

TEST_CASE("web testing server: it ends while its program still has a connection") {
  made_up_network net;
  std::optional<web::testing::server> lab(std::in_place, net, "https://lab.example");
  lab->answer("/", std::string(200'000, 'x')); // more than lies on the way
  const auto unread =
      net::run(net, [](auto& on) -> task<tls::secure_stream<net::testing::made_up_stream>> {
        auto stream = co_await tls::connect(on, "lab.example", 443);
        co_await say(stream, "GET / HTTP/1.1\r\n\r\n");
        co_return stream;
      });
  CHECK_EQ(lab->requests("/"), 1u);
  const auto before = net.loop().now();
  lab.reset();
  CHECK(net.loop().now() - before < 1_s);
}

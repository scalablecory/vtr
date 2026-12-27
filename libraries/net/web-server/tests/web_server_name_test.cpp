// web::found_as on a made-up network: who types the server's name, what the person at the console
// reads, and what happens when the name, the port or the network is not to be had.
#include "secure_caller.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/password.hpp>
#include <vtr/x509/certificate.hpp>

using namespace lamp_house;
using net::testing::made_up_link;

namespace {

constexpr io::ipv4_address nowhere{};

// The house, and somebody else at home on the same cable.
struct at_home : scene {
  explicit at_home(const char* who = "phone") : somebody(net, made_up_link::cable, who) {}
  [[nodiscard]] io::ipv4_address address() const { return net.address_on(made_up_link::cable); }
  // How many lines there are, and the last of them.
  [[nodiscard]] std::size_t lines() const { return net.told().size(); }
  [[nodiscard]] std::string last() const { return lines() != 0 ? net.told().back() : ""; }

  net::testing::made_up_neighbor somebody;
};

const web::from_everywhere everybody;
const web::found_as lamp("lamp");

task<void> is_opened(at_home& on) {
  co_await on.sleep(3_s);
  const io::ipv4_address found = co_await on.somebody.finds("lamp.local");
  CHECK(found == on.address());
  CHECK_EQ(on.last(), "serving on http://lamp.local:8080/porch");
  const std::string page = co_await answer_to(on.net, get("/porch", "lamp.local:8080"));
  CHECK(has(page, "200 OK"));
  on.stop();
  co_await on.sleep(1500_ms); // a goodbye counts after a second (RFC 6762 10.1)
  CHECK(on.somebody.knows("lamp.local") == nowhere);
}

// The server ends while somebody still waits for an answer, which takes two seconds.
task<void> ends_with_an_answer_open(at_home& on) {
  co_await on.sleep(3_s);
  CHECK(on.somebody.knows("lamp.local") == on.address());
  caller one(on.net);
  REQUIRE(co_await one.connect());
  (void)co_await one.say(get("/think"));
  co_await on.sleep(100_ms);
  on.stop();
  co_await on.sleep(1500_ms);
  CHECK(on.somebody.knows("lamp.local") == nowhere);
  const std::string answer = co_await one.hear();
  CHECK(has(answer, "thought"));
}

// Whether the web servers on the cable are asked for and this one is among the answers.
task<void> is_listed(at_home& on) {
  co_await on.sleep(3_s);
  constexpr std::string_view question("\0\0\0\0\0\1\0\0\0\0\0\0\5_http\4_tcp\5local\0\0\14\0\1",
                                      34);
  auto around = on.net.neighborhood();
  std::array<net::link_info, 1> link;
  (void)around.links(link);
  auto asker = around.ask(link[0].number);
  std::array<std::byte, 1500> room;
  std::ranges::copy(std::as_bytes(std::span(question)), room.begin());
  auto out = lease::borrow(room);
  out.set_region(0, static_cast<std::uint32_t>(question.size()));
  (void)co_await asker.send_to(
      std::move(out), {io::parse_ipv6("::ffff:224.0.0.251").value_or(io::ipv6_address{}), 5353});
  io::cancel_source late;
  const exec::executor::deadline limit(on.net.loop(), late, on.net.loop().now() + 1_s);
  const auto got = co_await asker.receive_from(lease::borrow(room), late.token());
  REQUIRE(got.status.has_value());
  const std::string_view answer(reinterpret_cast<const char*>(got.buffer.bytes().data()),
                                got.buffer.size());
  CHECK(has(answer, "\4lamp"));                                // the service's name
  CHECK(has(answer, std::string_view("\0\0\0\0\x1f\x90", 6))); // port 8080
  on.stop();
}

constexpr std::string_view allow_it =
    "refused lamp.fritz.box: a website could point its name here. If it is this server's, the "
    "program allows it with web::called{\"lamp.fritz.box\"}";

// The router calls the machine lamp.fritz.box, and somebody types that, more than once.
task<void> comes_by_the_routers_name(at_home& on) {
  co_await on.sleep(3_s);
  const std::size_t before = on.lines();
  for (int i = 0; i < 3; ++i)
    (void)co_await answer_to(on.net, get("/porch", "lamp.fritz.box:8080"));
  CHECK_EQ(on.lines(), before + 1);
  CHECK_EQ(on.last(), allow_it);
  co_await on.sleep(61_s);
  (void)co_await answer_to(on.net, get("/porch", "lamp.fritz.box"));
  CHECK_EQ(on.lines(), before + 2);
  // Far more than a name has: the line stays whole, and offers nothing to copy.
  co_await on.sleep(61_s);
  (void)co_await answer_to(on.net, get("/porch", std::string(200, 'x') + ".example"));
  CHECK(on.last().ends_with("xxx: a website could point its name here. If it is this server's, the "
                            "program allows it with web::called"));
  on.stop();
}

// Before the name is the server's own, the page leads to the address.
task<void> comes_before_the_name(at_home& on) {
  const std::string read = co_await answer_to(on.net, get("/porch", "lamp.fritz.box"));
  const std::string address =
      std::string("http://") + io::text(io::ipv4_endpoint{on.address(), 8080}).c_str() + "/";
  CHECK(read.ends_with("Open <a href=\"" + address + "\">" + address + "</a></p>"));
  on.stop();
}

// The longest name there can be: its page is not cut.
task<void> comes_to_a_long_name(at_home& on) {
  co_await on.sleep(3_s);
  const std::string read = co_await answer_to(on.net, get("/porch", "lamp.fritz.box"));
  CHECK(has(read, std::string(50, 'a') + ".local:8080/\">"));
  CHECK(read.ends_with(".local:8080/</a></p>"));
  on.stop();
}

// With a password the page is the same, and not that which asks for the password.
task<void> comes_to_a_guarded_one(at_home& on) {
  co_await on.sleep(3_s);
  const std::string read = co_await answer_to(on.net, get("/porch", "lamp.fritz.box"));
  CHECK(read.starts_with("HTTP/1.1 421") && has(read, "text/html"));
  CHECK(has(read, "<a href=\"http://lamp.local:8080/\">"));
  CHECK_EQ(on.last(), allow_it);
  on.stop();
}

// A website that points its name here reads nothing and changes nothing; every name that only this
// network can have is answered.
task<void> tells_foreign_names(at_home& on) {
  co_await on.sleep(3_s);
  for (const char* host :
       {"evil.example", "evil.example:8080", "lamp.local.evil.example", "xlocal.example",
        "lamp.internal.example", "notlocalhost.example", "evil.fritz.box", "evil.xlan"}) {
    const std::string name(host);
    const std::string read = co_await answer_to(on.net, get("/porch", name));
    CHECK(read.starts_with("HTTP/1.1 421"));
    CHECK(has(read, "text/html"));
    CHECK(read.ends_with("<p>This name is not known here. Open <a href=\"http://lamp.local:8080/\">"
                         "http://lamp.local:8080/</a></p>"));
    const std::string changed =
        co_await answer_to(on.net, "PUT /porch/on HTTP/1.1\r\nHost: " + name +
                                       "\r\nOrigin: http://" + name + "\r\n\r\n");
    CHECK(changed.starts_with("HTTP/1.1 421"));
  }
  CHECK(!on.home.lamp);
  for (const char* host : {"lamp.local", "Lamp.LOCAL.:8080", "lamp-12.local", "desk.local", "lamp",
                           "desk:8080", "lamp.home.arpa", "lamp.internal", "lamp.lan", "localhost",
                           "192.0.2.7:8080", "[fe80::1]:8080", "house.example"}) {
    const std::string read = co_await answer_to(on.net, get("/porch", host));
    CHECK(read.starts_with("HTTP/1.1 200"));
  }
  on.stop();
}

task<void> another_is_lamp(at_home& on) {
  co_await on.sleep(5_s);
  CHECK_EQ(on.last(), "serving on http://lamp-2.local:8080/porch (another machine is called lamp)");
  const io::ipv4_address found = co_await on.somebody.finds("lamp-2.local");
  CHECK(found == on.address());
  const std::string page = co_await answer_to(on.net, get("/porch", "lamp-2.local:8080"));
  CHECK(has(page, "200 OK"));
  on.stop();
}

task<void> port_is_kept(at_home& on) {
  co_await on.sleep(5_s);
  CHECK_EQ(on.lines(), 2u);
  CHECK_EQ(on.last(), "no name lamp.local: another program on this machine keeps UDP port 5353 for "
                      "itself. Open http://" +
                          std::string(io::text(on.address())) + ":8080/porch");
  const std::string page = co_await answer_to(on.net, get("/porch"));
  CHECK(has(page, "200 OK"));
  co_await on.sleep(1_min);
  CHECK_EQ(on.lines(), 2u); // once
  on.net.keep_mdns_port(false);
  co_await on.sleep(20_s);
  CHECK_EQ(on.last(), "serving on http://lamp.local:8080/porch");
  on.stop();
}

task<void> waits_for_a_network(at_home& on) {
  co_await on.sleep(5_s);
  CHECK_EQ(on.last(), "lamp.local waits for a network");
  on.net.join(made_up_link::cable);
  co_await on.sleep(10_s);
  CHECK_EQ(on.last(), "serving on http://lamp.local:8080/porch");
  const std::size_t before = on.lines();
  on.net.leave(made_up_link::cable); // for a moment, of which nobody needs to hear
  co_await on.sleep(500_ms);
  on.net.join(made_up_link::cable);
  co_await on.sleep(10_s);
  CHECK_EQ(on.lines(), before);
  on.stop();
}

// Somebody says of each name that it is theirs, as soon as the server has it.
task<void> loses_each_name(at_home& on) {
  std::string wanted = "lamp";
  std::size_t lost = 0;
  const time::instant end = on.net.loop().now() + 1_min;
  while (on.net.loop().now() < end) {
    co_await on.sleep(100_ms);
    const std::string whole = wanted + ".local";
    if (on.somebody.knows(whole.c_str()) != on.address())
      continue;
    // Once, and the server asks again whether it is so; and then to that.
    for (int i = 0; i < 5; ++i) {
      co_await on.somebody.says(whole.c_str(), io::ipv4_address::from_octets(192, 0, 2, 99), 120);
      co_await on.sleep(100_ms);
    }
    wanted = "lamp-" + std::to_string(++lost + 1);
  }
  constexpr std::size_t most = 1 + 60 / 5 + 1;
  CHECK(lost > most);
  CHECK(on.lines() > 2u);
  CHECK(on.lines() <= most);
  on.stop();
}

task<void> at_once(at_home& on) {
  on.stop();
  co_return;
}

// The certificate has the name; pages of a machine with that name have no say here.
task<void> shows_its_certificate(at_home& on) {
  co_await on.sleep(4_s);
  CHECK_EQ(on.last(), "serving on https://lamp.local:8080/porch");
  const std::vector<std::byte> bytes = certificate_in(file_of(on.net));
  const auto certificate = x509::parse(bytes);
  REQUIRE(certificate.has_value());
  for (const char* const host : {"lamp.local", "house.example", "localhost"})
    CHECK(x509::match_host(*certificate, *x509::reference_identity::from_host(host)).has_value());
  for (const auto& [origin, status] : {std::pair("https://lamp.local:9999", "403"),
                                       std::pair("https://house.example:9999", "204")}) {
    secure_caller page(on.net);
    co_await page.connect();
    co_await page.say("PUT /porch/on HTTP/1.1\r\nHost: localhost:8080\r\nContent-Length: 0\r\n"
                      "Origin: " +
                      std::string(origin) + "\r\n\r\n");
    const std::string answer = co_await page.hear();
    CHECK(has(answer, status));
  }
  on.stop();
}

// The certificate is for the second name too, from the first start on.
task<void> is_certified_as_the_second(at_home& on) {
  co_await on.sleep(5_s);
  CHECK_EQ(on.last(),
           "serving on https://lamp-2.local:8080/porch (another machine is called lamp)");
  const std::vector<std::byte> bytes = certificate_in(file_of(on.net));
  const auto certificate = x509::parse(bytes);
  REQUIRE(certificate.has_value());
  const auto second = *x509::reference_identity::from_host("lamp-2.local");
  CHECK(x509::match_host(*certificate, second).has_value());
  on.stop();
}

task<void> is_on_the_wireless(at_home& on) {
  co_await on.sleep(5_s);
  CHECK_EQ(on.last(), "lamp.local waits for a network"); // it is on the cable alone
  on.net.join(made_up_link::wireless);
  co_await on.sleep(5_s);
  CHECK_EQ(on.last(), "serving on http://lamp.local:8080/porch");
  CHECK(on.somebody.knows("lamp.local") == nowhere);
  on.stop();
}

// The computer itself is called lamp, and no responder of its system answers for that.
task<void> is_the_computers_name(at_home& on) {
  co_await on.sleep(5_s);
  const std::string address(io::text(on.address()));
  CHECK_EQ(on.last(), "no name lamp.local: this computer has that name; waiting whether it answers "
                      "for it itself. Open http://" +
                          address + ":8080/porch");
  CHECK(on.somebody.knows("lamp.local") == nowhere);
  co_await on.sleep(5_s);
  CHECK_EQ(on.last(), "serving on http://lamp.local:8080/porch");
  const io::ipv4_address found = co_await on.somebody.finds("lamp.local");
  CHECK(found == on.address());
  on.stop();
}

// A machine whose links the test makes up.
struct two_links {
  std::array<net::link_info, 2> all{};
  struct around {
    const std::array<net::link_info, 2>& all;
    std::size_t links(std::span<net::link_info> out) const noexcept {
      std::ranges::copy(all, out.begin());
      return all.size();
    }
  };
  [[nodiscard]] around neighborhood(const net::link_choice&) const noexcept { return {all}; }
};

std::string why_not(std::string_view name) {
  scene at;
  try {
    io::cancel_source stop;
    net::run(at.net, [&](auto& net) {
      return web::serve<lamp_api>(net, at.home, everybody, web::found_as(name), stop.token());
    });
  } catch (const vtr::invalid_argument& e) {
    CHECK(at.net.told().empty());
    return e.what();
  }
  return "it served";
}

} // namespace

TEST_CASE("web server name: a neighbor opens it by its name, until the server ends") {
  at_home at;
  play(at, is_opened, everybody, lamp);
  CHECK(at.ended - at.stopped < 1_s);
}

TEST_CASE("web server name: it goes when nobody is let in any more, before the last answer") {
  at_home at;
  play(at, ends_with_an_answer_open, everybody, lamp);
}

TEST_CASE("web server name: it is in the list of the web servers around") {
  at_home at;
  play(at, is_listed, everybody, lamp);
}

TEST_CASE("web server name: with one it tells a website's name that points here from its own") {
  at_home at;
  play(at, tells_foreign_names, everybody, lamp, web::called{"house.example"});
}

TEST_CASE("web server name: a line says how to allow a name that people come by") {
  at_home at;
  play(at, comes_by_the_routers_name, everybody, lamp);
}

TEST_CASE("web server name: until it has the name, who comes by another is led to the address") {
  at_home at;
  play(at, comes_before_the_name, everybody, lamp);
}

TEST_CASE("web server name: the page for another name holds the longest one twice") {
  at_home at;
  const web::found_as longest(std::string(50, 'a'));
  play(at, comes_to_a_long_name, everybody, longest);
}

TEST_CASE("web server name: with a password, too, another name leads to its own") {
  at_home at;
  play(at, comes_to_a_guarded_one, everybody, lamp, web::password_over_http{});
}

TEST_CASE("web server name: a name that another machine has becomes the next one, and is told") {
  at_home at("lamp");
  play(at, another_is_lamp, everybody, lamp);
}

TEST_CASE("web server name: without the port of names it serves, says why, and goes on trying") {
  at_home at;
  at.net.keep_mdns_port();
  play(at, port_is_kept, everybody, lamp);
}

TEST_CASE("web server name: without a network it waits for one") {
  at_home at;
  at.net.leave(made_up_link::cable);
  play(at, waits_for_a_network, everybody, lamp);
}

TEST_CASE("web server name: who takes one name after another does not fill the console") {
  at_home at;
  play(at, loses_each_name, everybody, lamp);
}

TEST_CASE("web server name: the end comes also while the name is still asked for") {
  at_home at;
  play(at, at_once, everybody, lamp);
  CHECK(at.ended - at.stopped < 1_s);
}

TEST_CASE("web server name: a certificate is for it, and pages from there have no say") {
  at_home at;
  play(at, shows_its_certificate, everybody, lamp, kept, web::called{"house.example"});
}

TEST_CASE("web server name: after a rename the certificate is for the name that it has then") {
  at_home at("lamp");
  play(at, is_certified_as_the_second, everybody, lamp, kept);
}

TEST_CASE("web server name: only the link that was named has it") {
  at_home at;
  play(at, is_on_the_wireless, everybody, web::found_as("lamp", {.only = "wireless"}));
}

TEST_CASE("web server name: the computer's own name comes later, and why is told meanwhile") {
  at_home at;
  at.net.call_machine("lamp");
  play(at, is_the_computers_name, everybody, lamp);
}

TEST_CASE("web server name: without a name an address is told that a browser can open") {
  const auto six = [](const char* text) { return *io::parse_ipv6(text); };
  two_links machine;
  CHECK(!web::detail::address_of(machine, {}).has_value());
  machine.all[0].ipv6[0] = six("fe80::7");
  machine.all[0].ipv6_count = 1;
  CHECK(!web::detail::address_of(machine, {}).has_value());
  machine.all[0].ipv6[1] = six("2001:db8::7");
  machine.all[0].ipv6_count = 2;
  CHECK(web::detail::address_of(machine, {}) == six("2001:db8::7"));
  machine.all[1].ipv4 = io::ipv4_address::from_octets(192, 0, 2, 7);
  CHECK(web::detail::address_of(machine, {}) == six("::ffff:192.0.2.7"));
  const auto line = web::detail::no_name_line({"http", "/porch", 80}, "lamp.local",
                                              mdns::trouble::port_taken, six("2001:db8::7"));
  CHECK(line.view().ends_with(". Open http://[2001:db8::7]:80/porch"));
}

TEST_CASE("web server name: what is no name is refused before it serves") {
  for (const std::string_view name : {"", "my lamp", "lamp.home", "-lamp", ".local", "lamp.local."})
    CHECK(why_not(name) != "it served");
  CHECK(why_not(std::string(51, 'a')) != "it served");
}

TEST_CASE("web server name: the lines for people") {
  using web::detail::name_line;
  CHECK_EQ(web::found_as("lamp").whole(), "lamp.local");
  CHECK_EQ(web::found_as("Lamp.LOCAL").whole(), "Lamp.local");
  CHECK_EQ(name_line({"http", "/", 80}, "lamp.local", "lamp").view(),
           "serving on http://lamp.local/");
  CHECK_EQ(name_line({"https", "/", 443}, "lamp.local", "lamp").view(),
           "serving on https://lamp.local/");
  CHECK_EQ(name_line({"https", "/porch", 80}, "lamp.local", "lamp").view(),
           "serving on https://lamp.local:80/porch");
  // The certificate is for the numbers to 9.
  const auto renamed = [](std::string_view scheme, std::string_view name) {
    return std::string(name_line({scheme, "/", 8080}, "lamp.local", name).view());
  };
  CHECK(renamed("https", "lamp-9").ends_with(":8080/ (another machine is called lamp)"));
  CHECK(
      renamed("https", "lamp-10")
          .ends_with(":8080/ (another machine is called lamp; browsers warn of its certificate)"));
  CHECK(renamed("http", "lamp-10").ends_with(":8080/ (another machine is called lamp)"));
  const web::detail::place_served at{"http", "/", 8080};
  CHECK_EQ(web::detail::no_name_line(at, "lamp.local", mdns::trouble::not_sent, {}).view(),
           "no name lamp.local: this machine's network stack fails to send or to receive");
  CHECK_EQ(web::detail::no_name_line(at, "lamp.local", "there is no memory for it", {}).view(),
           "no name lamp.local: there is no memory for it");
  // The longest are whole.
  const std::string fifty(50, 'a');
  const std::string page = "/" + std::string(web::detail::most_of_a_page - 1, 'p');
  const web::detail::place_served far{"https", page, 65535};
  CHECK(name_line(far, fifty + ".local", fifty + "-1000").view().ends_with("certificate)"));
  const auto long_address = *io::parse_ipv6("2001:db8:1111:2222:3333:4444:5555:6666");
  CHECK(web::detail::no_name_line(far, fifty + ".local", mdns::trouble::port_taken, long_address)
            .view()
            .ends_with(page));
  CHECK(web::detail::serving_line(far, long_address, true, long_address).view().ends_with(page));
}

// web::at: which texts it takes, who then reaches the server, and what it says when the machine
// has not the address.
#include "lamp_house.hpp"

#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/testing/testing.hpp>

using namespace lamp_house;
using net::testing::expect_failure;

namespace {

// How the endpoint that web::at makes of `text` is written, or "refused".
std::string read(const std::string& text) {
  try {
    const web::at made{std::string_view(text)};
    return std::string(io::text(made.where)) + (made.for_everybody() ? " for all" : " for me");
  } catch (const invalid_argument& e) {
    CHECK(e.is(web::serve_error::bad_address));
    CHECK(e.code() == errc::invalid_argument);
    return "refused";
  }
}

// The status that who asks at the machine's address gets, and who asks at 127.0.0.1, and the
// server's lines.
struct asked_at {
  std::string own, loopback;
  std::vector<std::string> told;
};
// The status of the answer there; "refused" when nobody listens.
task<std::string> answer_at(made_up_network& net, io::ipv6_endpoint to) {
  try {
    auto stream = co_await net.connect(to, {});
    if (!stream)
      co_return "none";
    std::string text = get("/porch", "lamp.example");
    auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
    out.set_region(0, static_cast<std::uint32_t>(text.size()));
    (void)co_await stream->write(std::move(out), {}, io::write_option::flush);
    std::string got(500, '\0');
    const auto in = co_await stream->read(lease::borrow(std::as_writable_bytes(std::span(got))));
    co_return in.status ? got.substr(9, 3) : "none";
  } catch (const connection_failure&) {
    co_return "refused";
  }
}
const io::ipv6_address own_four =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 2));

task<void> ask_both(scene& on, asked_at& out, std::uint16_t port) {
  out.own = co_await answer_at(on.net, {own_four, port});
  out.loopback = co_await answer_at(on.net, {here, port});
  on.stop();
}
template <class... Option>
asked_at served(std::uint16_t port, const Option&... option) {
  scene at;
  asked_at out;
  io::cancel_source stop;
  at.token = &stop;
  net::run(at.net, [&](auto&) {
    return when_both(serve_house<lamp_api>(at, option...), ask_both(at, out, port));
  });
  out.told.assign(at.net.told().begin(), at.net.told().end());
  return out;
}

} // namespace

TEST_CASE("web server: web::at takes an address and a port, and nothing else") {
  CHECK_EQ(read("10.0.0.7:8443"), "[::ffff:10.0.0.7]:8443 for all");
  CHECK_EQ(read("[fd00::7]:8443"), "[fd00::7]:8443 for all");
  CHECK_EQ(read("10.0.0.7:0"), "[::ffff:10.0.0.7]:0 for all");
  CHECK_EQ(read("10.0.0.7:65535"), "[::ffff:10.0.0.7]:65535 for all");
  // Every address, of both kinds.
  CHECK_EQ(read("0.0.0.0:80"), "[::]:80 for all");
  CHECK_EQ(read("[::]:80"), "[::]:80 for all");
  CHECK_EQ(read("127.0.0.1:80"), "[::ffff:127.0.0.1]:80 for me");
  CHECK_EQ(read("127.9.9.9:80"), "[::ffff:127.9.9.9]:80 for me");
  CHECK_EQ(read("[::1]:80"), "[::1]:80 for me");
  CHECK_EQ(read("[::ffff:127.0.0.1]:80"), "[::ffff:127.0.0.1]:80 for me");
  for (const char* const text : {"",
                                 ":",
                                 ":80",
                                 "80",
                                 "10.0.0.7",
                                 "10.0.0.7:",
                                 "10.0.0.7:65536",
                                 "10.0.0.7:165535",
                                 "10.0.0.7:4294967376",
                                 "10.0.0.7:-1",
                                 "10.0.0.7:+80",
                                 "10.0.0.7:80 ",
                                 " 10.0.0.7:80",
                                 "10.0.0:80",
                                 "10.0.0.256:80",
                                 "010.0.0.7:80",
                                 "fd00::7:80",
                                 "[fd00::7]",
                                 "[fd00::7:80",
                                 "fd00::7]:80",
                                 "[]:80",
                                 "[10.0.0.7]:80",
                                 "[fe80::1%eth0]:80",
                                 "localhost:80",
                                 "lamp.example:80",
                                 "http://10.0.0.7:80",
                                 "10.0.0.7:80/",
                                 "*:80"})
    CHECK_EQ(std::string(text) + " " + read(text), std::string(text) + " refused");
}

TEST_CASE("web server: a text in the source is read by the compiler, and both ways are one") {
  constexpr web::at four{"10.0.0.7:8443"};
  static_assert(four.where.port() == 8443);
  constexpr web::at six{"[fd00::7]:80"};
  static_assert(six.where.address() == *io::parse_ipv6("fd00::7"));
  const std::string text = "10.0.0.7:8443";
  CHECK(web::at{std::string_view(text)}.where == four.where);
  CHECK(web::at{text.c_str()}.where == four.where);
  CHECK(web::at{text}.where == four.where);
}

TEST_CASE("web server: at one address of the machine it serves who asks there, and says so") {
  const asked_at one = served(8443, web::at{"192.0.2.2:8443"});
  CHECK_EQ(one.own, "200"); // under a name that is not its own, as with from_everywhere
  CHECK_EQ(one.loopback, "refused");
  REQUIRE(one.told.size() == 1u);
  CHECK_EQ(one.told[0], "serving on http://192.0.2.2:8443/porch");
}

TEST_CASE("web server: at every address it is web::from_everywhere") {
  const asked_at all = served(8443, web::at{"0.0.0.0:8443"});
  const asked_at usual = served(8443, web::from_everywhere{}, web::port{8443});
  CHECK_EQ(all.own, "200");
  CHECK_EQ(all.loopback, "200");
  CHECK_EQ(usual.own, all.own);
  CHECK_EQ(usual.loopback, all.loopback);
  CHECK(all.told == usual.told);
}

TEST_CASE("web server: at 127.0.0.1 it is for this machine alone, as without web::at") {
  const asked_at mine = served(8443, web::at{"127.0.0.1:8443"});
  const asked_at usual = served(8443, web::port{8443});
  CHECK_EQ(mine.own, "refused");
  CHECK_EQ(mine.loopback, "421"); // another website's name points here
  CHECK_EQ(usual.own, mine.own);
  CHECK_EQ(usual.loopback, mine.loopback);
  CHECK(mine.told == usual.told);
}

TEST_CASE("web server: an address that the machine has not is told by its name") {
  for (const auto& [text, line] :
       {std::pair{"192.0.2.99:80", "192.0.2.99"}, std::pair{"[2001:db8::99]:80", "2001:db8::99"}}) {
    made_up_network net;
    house home;
    expect_failure(
        net,
        [&, given = web::at{std::string_view(text)}](auto& on) {
          return web::serve<lamp_api>(on, home, given);
        },
        web::serve_error::no_such_address);
    REQUIRE(net.told().size() == 1u);
    CHECK_EQ(net.told()[0], std::string(line) + " is no address of this machine");
  }
}

TEST_CASE("web server: a port that is taken at the address is told as one without web::at") {
  made_up_network net;
  house home;
  const auto taken = net.listen({own_four, 8443});
  expect_failure(
      net, [&](auto& on) { return web::serve<lamp_api>(on, home, web::at{"192.0.2.2:8443"}); },
      web::serve_error::port_taken);
  REQUIRE(net.told().size() == 1u);
  CHECK_EQ(net.told()[0], "port 8443 is in use: by another program, or this one runs already");
}

namespace {
std::string_view hall() { return "off"; }
struct hall_api : web::routes<web::get<"/porch", hall>> {};
// The server's lines, when each of two cores serves at `place`.
std::vector<std::string> told_by_two(std::string_view place) {
  made_up_network net;
  net::testing::made_up_cores cores(net, 2);
  const web::at given(place);
  net.after(1_s, [&] { net.press_ctrl_c(); });
  try {
    cores.run([](auto& on, const auto& at) { return web::serve<hall_api>(on, at); }, given);
  } catch (const state_conflict& e) {
    CHECK(e.is(web::serve_error::no_such_address));
  }
  return {net.told().begin(), net.told().end()};
}
} // namespace

TEST_CASE("web server: on several cores the address is told once, there or not") {
  CHECK(told_by_two("192.0.2.2:8443") ==
        std::vector<std::string>{"serving on http://192.0.2.2:8443/porch, on 2 cores"});
  CHECK(told_by_two("192.0.2.99:8443") ==
        std::vector<std::string>{"192.0.2.99 is no address of this machine"});
}

namespace {
// A machine without an operating system, whose address is there from the start.
struct machine : made_up_network {
  static constexpr bool has_loopback = false;
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept { return own_four; }
};
} // namespace

TEST_CASE("web server: a machine that is the program alone says the address once") {
  for (const char* const text : {"192.0.2.2:80", "0.0.0.0:80"}) {
    scene_on<machine> at;
    play(
        at,
        [](scene_on<machine>& on) -> task<void> {
          (void)co_await on.sleep(3_s);
          on.stop();
        },
        web::at{std::string_view(text)});
    REQUIRE(at.net.told().size() == 1u);
    CHECK_EQ(at.net.told()[0], "serving on http://192.0.2.2:80/porch");
  }
}

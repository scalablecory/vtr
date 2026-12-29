// A made_up_network: the contract of every network, its machines and what goes wrong with them,
// its time and its random numbers, and what expect_failure says.
#include "small_programs.hpp"

#include <algorithm>
#include <array>
#include <vtr/coro/when_all.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/net/testing/datagram_server.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/net/testing/system_network_checks.hpp>
#include <vtr/x509/pem.hpp>
#include <vtr/x509/private_key.hpp>

namespace {

// The addresses that the network's own resolver has for `name`, as text, or how it ended.
task<std::string> look_up(auto& net, std::string_view name, dns::family kind) {
  auto names = net.resolver();
  const dns::result found = co_await names.resolve(name, kind);
  if (found.code != dns::status::ok)
    co_return "status " + std::to_string(static_cast<int>(found.code));
  co_return kind == dns::family::ipv4 ? io::text(found.v4(0)).c_str()
                                      : io::text(found.v6(0)).c_str();
}
std::string found(made_up_network& net, std::string_view name, dns::family kind) {
  return net::run(net, [&](auto& on) { return look_up(on, name, kind); });
}
std::string ended_as(dns::status code) {
  return "status " + std::to_string(static_cast<int>(code));
}

// How a connection to `to` went.
task<std::string> knock(auto& net, io::ipv6_endpoint to, time::duration most) {
  try {
    const auto got =
        co_await io::within(net.loop(), most, [&](auto stop) { return net.connect(to, stop); });
    co_return got ? "connected" : "stopped";
  } catch (const connection_failure& e) {
    co_return e.is(errc::connection_refused) ? "refused"
    : e.is(errc::timed_out)                  ? "timed out"
                                             : "something else";
  }
}

// What expect_failure says of a program that `launch` starts.
std::string said(made_up_network& net, auto launch, auto code) {
  try {
    expect_failure(net, launch, code);
  } catch (const net::testing::unexpected_end& e) {
    return e.what();
  }
  return "as expected";
}

std::array<std::byte, 16> numbers_of(std::uint64_t seed) {
  made_up_network net({.seed = seed});
  std::array<std::byte, 16> out;
  CHECK(net.entropy().fill(out));
  return out;
}

} // namespace

TEST_CASE("network-testing: the made-up network is one as a system's") {
  CHECK(net::testing::passes_suite<made_up_network>(net::testing::loopback6));
  CHECK(net::testing::passes_suite<made_up_network>(net::testing::loopback4));
}

TEST_CASE("network-testing: a machine has a name and an address of each family") {
  made_up_network net;
  net.add_host("lab.example");
  const auto six = found(net, "lab.example", dns::family::ipv6);
  CHECK_EQ(six, "2001:db8:1::1");
  CHECK_EQ(found(net, "LAB.example.", dns::family::ipv6), six);
  CHECK_EQ(six, io::text(net.address_of("lab.example")).c_str());
  CHECK_EQ(found(net, "lab.example", dns::family::ipv4), "198.18.0.1");
  CHECK_EQ(found(net, "other.example", dns::family::ipv6), ended_as(dns::status::no_such_name));
  CHECK_EQ(found(net, "a..example", dns::family::ipv6), ended_as(dns::status::bad_name));
  CHECK_EQ(found(net, "localhost", dns::family::ipv6), "::1");
  CHECK_EQ(found(net, "192.0.2.77", dns::family::ipv4), "192.0.2.77");
  CHECK_EQ(found(net, "192.0.2.77", dns::family::ipv6), ended_as(dns::status::no_data));
}

TEST_CASE("network-testing: a name under .local is found when the test made its machine") {
  made_up_network net;
  CHECK_EQ(found(net, "grinder.local", dns::family::ipv6), ended_as(dns::status::local_name));
  expect_failure(
      net, [](auto& on) { return ask(on, "grinder.local"); }, net::connect_error::local_name);
  server grinder(net, "grinder.local", 7000, {step::says("hot"), step::hangs_up()});
  CHECK_EQ(net::run(net, [](auto& on) { return ask(on, "grinder.local"); }), "hot");
}

TEST_CASE("network-testing: a machine whose name is an address has that one") {
  made_up_network net;
  server six(net, "2001:db8:77::7", 7000, {step::says("six"), step::hangs_up()});
  server four(net, "203.0.113.7", 7000, {step::says("four"), step::hangs_up()});
  CHECK_EQ(net::run(net, [](auto& on) { return ask(on, "2001:db8:77::7"); }), "six");
  CHECK_EQ(net::run(net, [](auto& on) { return ask(on, "203.0.113.7"); }), "four");
}

TEST_CASE("network-testing: what is no name, or this machine, makes no machine") {
  made_up_network net;
  const auto refused = [&](std::string_view name) {
    try {
      net.add_host(name);
    } catch (const invalid_argument&) {
      return true;
    }
    return false;
  };
  CHECK(refused(""));
  CHECK(refused("a..example"));
  CHECK(refused("two words"));
  CHECK(refused("::1"));
  CHECK(refused("127.0.0.1"));
  CHECK(!refused("lab.example"));
  bool unknown = false;
  try {
    net.silence("other.example");
  } catch (const state_conflict& e) {
    unknown = e.is(errc::not_found);
  }
  CHECK(unknown);
}

TEST_CASE("network-testing: each failure of the network has its text") {
  made_up_network net;
  CHECK_EQ(said(net, ask_lab, net::connect_error::no_such_name), "as expected");
  net.add_host("lab.example");
  CHECK_EQ(said(net, ask_lab, net::connect_error::nobody_answers), "as expected");
  net.names_silent();
  CHECK_EQ(said(net, ask_lab, net::connect_error::names_silent), "as expected");
  net.names_silent(false);
  net.unplug();
  CHECK_EQ(said(net, ask_lab, net::connect_error::names_silent), "as expected");
  net.plug_in();
  const auto before = net.loop().now();
  CHECK_EQ(said(net, ask_lab, net::connect_error::nobody_answers), "as expected");
  CHECK(net.loop().now() - before < 1_s);
  // A name server that comes back while somebody asks is asked again.
  net.names_silent();
  net.after(2_s, [&] { net.names_silent(false); });
  CHECK_EQ(said(net, ask_lab, net::connect_error::nobody_answers), "as expected");
}

TEST_CASE("network-testing: a machine refuses, is silent, or does not exist") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {});
  const auto lab_at = net.address_of("lab.example");
  const auto knocked = [&](io::ipv6_endpoint to, time::duration most) {
    return net::run(net, [&](auto& on) { return knock(on, to, most); });
  };
  CHECK_EQ(knocked({lab_at, 7000}, 1_s), "connected");
  CHECK_EQ(knocked({lab_at, 7001}, 1_s), "refused");
  net.silence("lab.example");
  CHECK_EQ(knocked({lab_at, 7000}, 60_s), "stopped");
  const auto begin = net.loop().now();
  CHECK_EQ(knocked({lab_at, 7000}, 1_h), "timed out");
  CHECK(net.loop().now() - begin == 127_s);
  net.silence("lab.example", false);
  CHECK_EQ(knocked({lab_at, 7000}, 1_s), "connected");
  const auto nobody = *io::parse_ipv6("2001:db8:99::1");
  CHECK_EQ(knocked({nobody, 7000}, 1_h), "timed out");
  // While the cable is out; and it is plugged in again while somebody tries.
  net.unplug();
  net.after(10_s, [&] { net.plug_in(); });
  CHECK_EQ(knocked({lab_at, 7000}, 5_s), "stopped");
  CHECK_EQ(knocked({lab_at, 7000}, 60_s), "connected");
}

TEST_CASE("network-testing: the machine's connections to itself need no cable") {
  made_up_network net;
  net.unplug();
  const auto itself = [&](auto& on) -> task<bool> {
    net::testing::connection<made_up_network> both;
    co_await net::testing::connect_to_itself(on, net::testing::loopback6, &both);
    (void)co_await both.from.write(text_lease("hello"));
    std::array<std::byte, 9> room;
    const auto got = co_await io::within(
        on.loop(), 1_s, [&](auto stop) { return both.to.read(lease::borrow(room), stop); });
    const bool heard = got.status && *got.status == 5;
    co_return heard&& both.from.peer_endpoint() == both.to.local_endpoint();
  };
  CHECK(net::run(net, itself));
}

TEST_CASE("network-testing: a listener that closes resets who was not accepted") {
  made_up_network net;
  const auto early = [](auto& on) -> task<void> {
    auto door = on.listen({net::testing::loopback6, 80});
    auto caller = co_await on.connect({net::testing::loopback6, 80});
    door.close();
    (void)co_await read_all(*caller);
  };
  expect_failure(net, early, errc::connection_reset);
}

TEST_CASE("network-testing: listening is for this machine's own addresses") {
  made_up_network net;
  net.add_host("lab.example");
  for (const auto at : {net.address_of("lab.example"), *io::parse_ipv6("2001:db8:99::1")}) {
    errc why{};
    try {
      auto door = net.listen({at, 80});
    } catch (const invalid_argument& e) {
      why = e.code();
    }
    CHECK(why == errc::address_unavailable);
  }
}

TEST_CASE("network-testing: the same seed gives the same numbers, another one others") {
  CHECK(numbers_of(1) == numbers_of(1));
  CHECK(numbers_of(1) != numbers_of(2));
}

TEST_CASE("network-testing: bytes can arrive in pieces") {
  const std::string long_text(5000, 'x');
  const auto pieces_of = [](made_up_config how, const std::string& text) {
    made_up_network net(how);
    server lab(net, "lab.example", 7000, {step::says(text), step::hangs_up()});
    std::vector<std::size_t> sizes = net::run(net, [](auto& on) { return reads(on); });
    std::size_t sum = 0;
    for (const std::size_t each : sizes)
      sum += each;
    CHECK_EQ(sum, text.size());
    return sizes;
  };
  const auto pieces = [&](made_up_config how) { return pieces_of(how, long_text); };
  CHECK_EQ(pieces({}).size(), 2u); // reads() takes 4096 bytes at a time
  CHECK(pieces({.in_pieces = true}).size() > 39);
  int cut = 0; // a line of five bytes, with a hundred seeds
  for (unsigned seed = 1; seed <= 100; ++seed)
    cut += pieces_of({.seed = seed, .in_pieces = true}, "21.5\n").size() > 1 ? 1 : 0;
  CHECK(cut > 10);
  CHECK(cut < 90);
  CHECK(pieces({.in_pieces = true}) == pieces({.in_pieces = true}));
  CHECK(pieces({.in_pieces = true}) != pieces({.seed = 2, .in_pieces = true}));
}

TEST_CASE("network-testing: the date is the test's, and goes on with the time") {
  made_up_network net;
  CHECK_EQ(net.wall_clock().unix_ms(), 1'782'907'200'000u); // noon on 1 July 2026
  net::run(net, [](auto& on) { return rest(on, 90_s + 7_us); });
  CHECK_EQ(net.wall_clock().unix_ms(), 1'782'907'290'000u);
  CHECK_EQ(net.wall_clock().unix_ns(), 1'782'907'290'000'007'000u);
  net.set_date(2036, 2, 29);
  CHECK_EQ(net.wall_clock().unix_ms(), 2'087'899'200'000u);
  net.has_slept(1_h); // the time of day went on, and the program's own did not
  const auto before = net.loop().now();
  CHECK_EQ(net.wall_clock().unix_ms(), 2'087'902'800'000u);
  net.set_date(2036, 2, 29);
  CHECK_EQ(net.wall_clock().unix_ms(), 2'087'899'200'000u);
  CHECK(net.loop().now() == before);
}

TEST_CASE("network-testing: a server's files are for its name, its dates, and from the authority") {
  made_up_network net;
  const std::int64_t now = net.wall_clock().unix_ms() / 1000;
  const auto files = net.certificate_for("shop.example", 30);
  const auto chain = x509::read_pem(files.chain);
  REQUIRE(chain.has_value());
  REQUIRE(chain->certificates().size() == 2u);
  const x509::certificate& own = chain->certificates()[0];
  std::vector<std::string_view> names;
  for (const std::string_view name : own.dns_names())
    names.push_back(name);
  CHECK(names == std::vector<std::string_view>{"shop.example"});
  CHECK_EQ(own.not_before, now - 60 * 86400);
  CHECK_EQ(own.not_after, now + 30 * 86400);
  const x509::certificate_list trusted = net.authorities();
  CHECK(std::ranges::equal(chain->encoded()[1], trusted.encoded()[0]));

  std::array<std::byte, 32> key;
  REQUIRE(x509::read_p256_key(files.key, key).has_value());
  const auto signer = crypto::ecdsa_p256_sha256::signer::from_private(key);
  REQUIRE(signer.has_value());
  CHECK(std::ranges::equal(own.key.key, signer->public_key()));
}

TEST_CASE("network-testing: expect_failure names both failures, the time and the seed") {
  made_up_network net;
  const auto fails = [](auto& on) -> task<void> {
    co_await on.loop().sleep_for(1500_ms);
    raise<io_failure>(errc::io_failure);
  };
  CHECK_EQ(said(net, fails, errc::io_failure), "as expected");
  CHECK_EQ(said(net, fails, net::connect_error::no_such_name),
           "expected the failure \"there is no such name\", and it was \"" +
               std::string(io_failure(errc::io_failure).what()) + "\", after 1.5 s");
  CHECK_EQ(said(
               net, [](auto& on) { return rest(on, 2_s); }, net::connect_error::no_such_name),
           "expected the failure \"there is no such name\", and the program ended without one, "
           "after 2 s");
  const auto throws_a_number = [](auto& on) -> task<void> {
    std::array<std::byte, 4> four;
    (void)on.entropy().fill(four);
    throw 5;
    co_return;
  };
  CHECK_EQ(said(net, throws_a_number, net::connect_error::no_such_name),
           "expected the failure \"there is no such name\", and it was something that is no "
           "std::exception, after 0 s (seed 1)");
}

namespace {
// After a second: the keys, or, with a source, the end of the wait for them.
task<void> press_or_stop(made_up_network& net, io::cancel_source* stop) {
  (void)co_await net.loop().sleep_for(1_s);
  if (stop == nullptr)
    net.press_ctrl_c();
  else
    stop->request_cancel();
}
task<void> two_wait(made_up_network& net) {
  net.tell("before");
  const auto before = net.loop().now();
  const auto [first, second, pressed] =
      co_await when_all(net.ctrl_c(), net.ctrl_c(), press_or_stop(net, nullptr));
  CHECK(first);
  CHECK(second);
  CHECK(net.loop().now() - before >= 1_s);
  net.tell("after");
}
task<void> one_is_stopped(made_up_network& net) {
  io::cancel_source stop;
  const auto [heard, stopped] =
      co_await when_all(net.ctrl_c(stop.token()), press_or_stop(net, &stop));
  CHECK(!heard);
}
} // namespace

TEST_CASE("network-testing: Ctrl-C reaches all who wait for it, and what a program tells is kept") {
  made_up_network net;
  net::run(net, two_wait);
  REQUIRE(net.told().size() == 2u);
  CHECK_EQ(net.told()[0], "before");
  CHECK_EQ(net.told()[1], "after");
}

TEST_CASE("network-testing: a wait for Ctrl-C can be stopped, and nobody waits after it") {
  made_up_network net;
  net::run(net, one_is_stopped);
  // A test that presses the keys of a program that does not listen has a mistake.
  const auto [panicked, text] = testing::panics_with([&] { net.press_ctrl_c(); });
  CHECK(panicked);
  CHECK(text.find("the program does not wait for it") != std::string::npos);
}

TEST_CASE("network-testing: a file with a secret is kept, cut to the room, and refused if locked") {
  made_up_network net;
  std::array<std::byte, 8> room{};
  CHECK(!net.read_secret("house.key", room).has_value());
  const std::string_view key = "secret";
  net.write_secret("house.key", std::as_bytes(std::span(key)));
  const auto whole = net.read_secret("house.key", room);
  REQUIRE(whole.has_value());
  CHECK_EQ(whole->size, 6u);
  CHECK(!whole->others_can_read);
  CHECK(std::memcmp(room.data(), key.data(), 6) == 0);
  const auto cut = net.read_secret("house.key", std::span(room).first(2));
  REQUIRE(cut.has_value());
  CHECK_EQ(cut->size, 2u);
  CHECK(net.lock_secret("house.key").has_value());

  net.files()["house.key"].others_can_read = true;
  CHECK(net.read_secret("house.key", room)->others_can_read);
  net.write_secret("house.key", {}); // a new file, which only its writer can read
  CHECK(!net.read_secret("house.key", room)->others_can_read);
  net.disk_without_rights();
  net.write_secret("house.key", {});
  CHECK(net.read_secret("house.key", room)->others_can_read);
  CHECK(net.read_secret("house.key", room)->others_can_write);
  net.files()["house.key"].locked = true;
  const auto reads = [](auto& on) -> task<void> {
    std::array<std::byte, 8> bytes;
    (void)on.read_secret("house.key", bytes);
    co_return;
  };
  const auto writes = [](auto& on) -> task<void> {
    on.write_secret("house.key", {});
    co_return;
  };
  expect_failure(net, reads, net::secret_file_error::cannot_read);
  expect_failure(net, writes, net::secret_file_error::cannot_write);
}

TEST_CASE("network-testing: a datagram to another machine is lost") {
  made_up_network net;
  net.add_host("lab.example");
  const auto sends = [](auto& on, io::ipv6_address to) -> task<bool> {
    auto socket = on.bind({{}, 0});
    std::array<std::byte, 64> room;
    const auto sent = co_await socket.send_to(text_lease("hello"), {to, 53});
    CHECK(sent.status.has_value());
    const auto got = co_await io::within(
        on.loop(), 1_h, [&](auto stop) { return socket.receive_from(lease::borrow(room), stop); });
    co_return !got.status && got.status.error() == io::error::timed_out;
  };
  const auto lab = net.address_of("lab.example");
  CHECK(net::run(net, [&](auto& on) { return sends(on, lab); })); // and nobody says so
}

namespace {

// Sends "hello" to `to`, and gives every answer of the next ten seconds, with who sent it and
// after how many milliseconds.
task<std::string> greet(made_up_network& on, io::ipv6_endpoint own, io::ipv6_endpoint to) {
  auto socket = on.bind(own);
  const time::instant begin = on.loop().now();
  (void)co_await socket.send_to(text_lease("hello"), to);
  std::string all;
  while (true) {
    std::array<std::byte, 64> room;
    const auto got = co_await io::within(on.loop(), begin + 10_s - on.loop().now(), [&](auto stop) {
      return socket.receive_from(lease::borrow(room), stop);
    });
    if (!got.status)
      co_return all;
    const auto bytes = got.buffer.bytes();
    all += std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()) + " " +
           (got.status->source == to ? "from there" : "from elsewhere") + " after " +
           std::to_string((on.loop().now() - begin).count_ms()) + "; ";
  }
}

} // namespace

TEST_CASE("network-testing: a datagram server hears who asks, and answers when it likes") {
  made_up_network net;
  std::string heard;
  net::testing::datagram_server lab(net, "lab.example", 53, [&](auto& self, const auto& got) {
    heard += std::to_string(got.bytes.size()) + " bytes from " + io::text(got.from).c_str() + "; ";
    self.says(got, std::as_bytes(std::span("one", 3)));
    self.says(got, std::as_bytes(std::span("two", 3)), 2_s);
  });
  const std::string answers = "one from there after 20; two from there after 2020; ";
  const io::ipv6_endpoint six(net.address_of("lab.example"), 53);
  CHECK_EQ(net::run(net, [&](auto& on) { return greet(on, {{}, 5000}, six); }), answers);
  CHECK_EQ(heard, "5 bytes from [2001:db8::2]:5000; ");

  heard.clear(); // the same machine by its other address, from a socket with an address
  const io::ipv6_endpoint four(
      io::ipv6_address::mapped(io::ipv4_address::from_octets(198, 18, 0, 1)), 53);
  const auto own = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 2));
  CHECK_EQ(net::run(net, [&](auto& on) { return greet(on, {own, 5001}, four); }), answers);
  CHECK_EQ(heard, "5 bytes from [::ffff:192.0.2.2]:5001; ");
}

TEST_CASE("network-testing: a datagram is lost on the way there, and on the way back") {
  made_up_network net;
  int heard = 0;
  net::testing::datagram_server lab(net, "lab.example", 53, [&](auto& self, const auto& got) {
    ++heard;
    self.says(got, got.bytes, 1_s);
  });
  const io::ipv6_endpoint there(net.address_of("lab.example"), 53);
  const auto asks = [&](auto& on) { return greet(on, {}, there); };

  net.silence("lab.example");
  CHECK_EQ(net::run(net, asks), "");
  net.silence("lab.example", false);
  net.unplug();
  CHECK_EQ(net::run(net, asks), "");
  net.plug_in();
  CHECK_EQ(heard, 0);
  net.after(5_ms, [&] { net.unplug(); }); // while the question is on its way
  CHECK_EQ(net::run(net, asks), "");
  CHECK_EQ(heard, 0);
  net.plug_in();
  net.after(500_ms, [&] { net.unplug(); }); // before it answers
  CHECK_EQ(net::run(net, asks), "");
  CHECK_EQ(heard, 1);
  net.plug_in();
  net.after(1015_ms, [&] { net.unplug(); }); // while the answer is on its way
  CHECK_EQ(net::run(net, asks), "");
  CHECK_EQ(heard, 2);
  net.plug_in();
  CHECK_EQ(net::run(net, asks), "hello from there after 1020; ");
}

TEST_CASE("network-testing: the processor has no instructions for AES-GCM until the test says so") {
  made_up_network net;
  net::testing::detail::made_up_core core(net);
  CHECK(!net.crypto_features().aes && !net.crypto_features().clmul);
  net.processor_has({.aes = true});
  CHECK(net.crypto_features().aes && !net.crypto_features().clmul);
  CHECK(core.crypto_features().aes && !core.crypto_features().clmul);
}

TEST_CASE("network-testing: a machine has one datagram server at a port, for as long as it lives") {
  made_up_network net;
  const auto silent = [](auto&, const auto&) {};
  int heard = 0;
  const auto counts = [&](auto&, const auto&) { ++heard; };
  {
    net::testing::datagram_server lab(net, "lab.example", 53, silent);
    const net::testing::datagram_server beside(net, "lab.example", 54, counts);
    const net::testing::datagram_server other(net, "other.example", 53, counts);
    bool taken = false;
    bool no_name = false;
    try {
      const net::testing::datagram_server again(net, "lab.example", 53, silent);
    } catch (const state_conflict& e) {
      taken = e.is(errc::address_in_use);
    }
    try {
      const net::testing::datagram_server nowhere(net, "no name", 53, silent);
    } catch (const invalid_argument&) {
      no_name = true;
    }
    CHECK(taken);
    CHECK(no_name);
    const io::ipv6_endpoint port_54(net.address_of("lab.example"), 54);
    CHECK_EQ(net::run(net, [&](auto& on) { return greet(on, {}, port_54); }), "");
    CHECK_EQ(heard, 1);
  }
  const io::ipv6_endpoint there(net.address_of("lab.example"), 53);
  CHECK_EQ(net::run(net, [&](auto& on) { return greet(on, {}, there); }), "");
  CHECK_EQ(heard, 1);
}

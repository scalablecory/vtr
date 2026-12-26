// web::serve over https on a made-up network: who believes it, what it keeps, what it does with
// a kept key that is not good, and its end.
#include "secure_caller.hpp"
#include <algorithm>
#include <array>
#include <string>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>
#include <vtr/x509/certificate.hpp>

using namespace lamp_house;

namespace {

constexpr std::string_view address = "https://localhost:8080/porch";

// What a web::client gets that knows this certificate, or none.
task<std::string> asks(scene& on, std::vector<std::byte> known, std::string_view at = address) {
  web::client_options options;
  if (!known.empty())
    options.exactly = std::span<const std::byte>(known);
  web::client web(on.net, options);
  try {
    auto page = co_await web.get(at);
    co_return co_await page.text();
  } catch (const vtr::failure& e) {
    co_return std::string(e.what());
  }
}

// One start of the server, at which a client that knows the kept certificate asks once.
task<void> ask_once(scene& on) {
  on.got.push_back(co_await asks(on, certificate_in(file_of(on.net))));
  on.stop();
}
// Why a start fails, on a network where `prepare` has been.
template <class... Option>
std::string why_not(scene& at, const Option&... option) {
  try {
    io::cancel_source stop;
    net::run(at.net, [&](auto& net) {
      return web::serve<lamp_api>(net, at.home, option..., stop.token());
    });
  } catch (const vtr::failure& e) {
    return e.what();
  }
  return "it served";
}

std::size_t count(std::string_view text, std::string_view part) {
  std::size_t times = 0;
  for (std::size_t at = 0; (at = text.find(part, at)) != std::string_view::npos; at += part.size())
    ++times;
  return times;
}

} // namespace

TEST_CASE("web server https: it says where it serves, and the fingerprint of its certificate") {
  scene at;
  play(at, ask_once, kept);
  REQUIRE(at.got.size() == 1u);
  CHECK_EQ(at.got[0], "off");
  REQUIRE(at.net.told().size() == 2u);
  const auto known = certificate_in(file_of(at.net));
  CHECK_EQ(at.net.told()[0],
           "its certificate is its own, so browsers ask before they trust it: SHA-256 " +
               std::string(x509_crypto::fingerprint(known).view()));
  CHECK_EQ(at.net.told()[1], "serving on https://127.0.0.1:8080/");
}

TEST_CASE("web server https: without a place to keep it, each start has another certificate") {
  scene at;
  const auto client = [](scene& on) -> task<void> {
    on.got.push_back(co_await asks(on, {}));
    on.stop();
  };
  play(at, client, web::https{});
  play(at, client, web::https{});
  // Who does not know the certificate does not believe it.
  REQUIRE(at.got.size() == 2u);
  CHECK_EQ(at.got[0], "its certificate is from nobody that is trusted here");
  REQUIRE(at.net.told().size() == 4u);
  CHECK(at.net.told()[0] != at.net.told()[2]);
  CHECK(at.net.files().empty());
}

TEST_CASE("web server https: the kept one is the same after a restart, and nothing is written") {
  scene at;
  play(at, ask_once, kept);
  const auto first = file_of(at.net);
  at.net.set_date(2031, 1, 1);
  play(at, ask_once, kept);
  CHECK(file_of(at.net) == first);
  REQUIRE(at.got.size() == 2u);
  CHECK_EQ(at.got[1], "off");
  CHECK_EQ(at.net.told()[0], at.net.told()[2]);
}

template <class Path>
concept path_taken = requires(Path&& path) { web::kept_in(static_cast<Path &&>(path)); };

TEST_CASE(
    "web server https: a path that is made in the call, and gone after it, does not compile") {
  CHECK(!path_taken<std::string>);
  CHECK(path_taken<std::string&>);
  CHECK(path_taken<std::string_view>);
  CHECK(path_taken<const char*>);
}

TEST_CASE("web server https: its names are localhost, the loopback addresses and those called") {
  scene at;
  play(at, ask_once, kept);
  const auto first = file_of(at.net);
  const web::called names{"porch.example", "10.0.0.7", "[fd00::7]"};
  play(at, ask_once, kept, names);
  CHECK_EQ(at.got[1], "off");
  // Another certificate, for the same key, and it is kept from then on.
  const auto second = file_of(at.net);
  CHECK(certificate_in(second) != certificate_in(first));
  CHECK(key_in(second) == key_in(first));
  play(at, ask_once, names, kept);
  CHECK(file_of(at.net) == second);

  const auto der = certificate_in(second);
  const auto certificate = x509::parse(der);
  REQUIRE(certificate.has_value());
  const auto is_for = [&](std::string_view host) {
    return x509::match_host(*certificate, *x509::reference_identity::from_host(host)).has_value();
  };
  for (const char* host : {"localhost", "127.0.0.1", "::1", "porch.example", "10.0.0.7", "fd00::7"})
    CHECK(is_for(host));
  for (const char* host : {"house.example", "127.0.0.2", "10.0.0.8"})
    CHECK(!is_for(host));
}

TEST_CASE("web server https: a name that no certificate can have, or too many, is said") {
  scene at;
  CHECK(has(why_not(at, web::https{}, web::called{"porch example"}),
            "neither a host name nor an address"));
  const std::string longest(63, 'a');
  const std::string name = longest + "." + longest + "." + longest + ".example";
  CHECK_EQ(why_not(at, kept, web::called{name, name, name, name, name, name}),
           "the names in web::called are too long together for one certificate");
  CHECK(at.net.files().empty());
  CHECK(at.net.told().empty());
}

TEST_CASE("web server https: a kept key that is damaged, or something else, stays as it is") {
  scene at;
  play(at, ask_once, kept);
  const auto good = file_of(at.net);
  auto& file = file_of(at.net);
  const auto refused = [&](std::string_view why) {
    const auto before = file;
    const std::string said = why_not(at, kept);
    CHECK(has(said, why));
    CHECK(file == before);
  };
  constexpr std::string_view damaged = "the server's kept key is damaged";
  constexpr std::string_view foreign = "is something else";
  file.resize(good.size() / 2);
  refused(damaged);
  file.clear();
  refused(damaged);
  file = good;
  file[30] ^= std::byte{1};
  refused(damaged);
  file = good;
  file.push_back(std::byte{0});
  refused(damaged);
  file.resize(100'000);
  refused(damaged);
  const std::string_view letter = "Dear neighbour, the key is under the mat.";
  file.assign(std::as_bytes(std::span(letter)).begin(), std::as_bytes(std::span(letter)).end());
  refused(foreign);
  file = good;
  file[14] = std::byte{'2'}; // a version that is to come
  refused(foreign);
  file = good;
  at.net.files()[std::string(key_file)].locked = true;
  refused("cannot be read");
}

TEST_CASE("web server https: a key that others can read is told, and served with") {
  scene at;
  play(at, ask_once, kept);
  at.net.files()[std::string(key_file)].others_can_read = true;
  play(at, ask_once, kept);
  REQUIRE(at.net.told().size() == 5u);
  CHECK_EQ(at.net.told()[2],
           "house.key holds the server's key, and others on this machine can read it: chmod 600 "
           "helps, or another disk if that changes nothing");
  CHECK_EQ(at.got[1], "off");
}

TEST_CASE("web server https: a disk that knows no rights is told when the key is made, and once") {
  scene at;
  at.net.disk_without_rights();
  const auto warnings = [&] {
    return std::ranges::count_if(at.net.told(),
                                 [](const std::string& line) { return has(line, "chmod 600"); });
  };
  play(at, ask_once, kept);
  CHECK_EQ(warnings(), 1);
  play(at, ask_once, kept, web::called{"porch.example"}); // read, and written anew
  CHECK_EQ(warnings(), 2);
}

namespace {
// A place as kept::value makes them, without its medium.
struct shelf {
  std::optional<web::kept_identity> there;
  int saves = 0;
  task<std::optional<web::kept_identity>> load() { co_return there; }
  task<void> save(web::kept_identity value) {
    there = value;
    ++saves;
    co_return;
  }
};
} // namespace

TEST_CASE(
    "web server https: a place of kept::value keeps it too, and what is wrong there is said") {
  scene at;
  shelf place;
  const web::https on_the_shelf{.credentials = web::kept_in(place)};
  const auto client = [](scene& on) -> task<void> {
    on.stop();
    co_return;
  };
  play(at, client, on_the_shelf);
  CHECK_EQ(place.saves, 1);
  play(at, client, on_the_shelf);
  CHECK_EQ(place.saves, 1);
  REQUIRE(at.net.told().size() == 4u);
  CHECK_EQ(at.net.told()[0], at.net.told()[2]);
  play(at, client, on_the_shelf, web::called{"porch.example"});
  CHECK_EQ(place.saves, 2);
  // No key, a certificate that is none, and one that is for another key.
  const auto good = *place.there;
  constexpr std::string_view damaged = "the server's kept key is damaged";
  place.there->key = {};
  CHECK(has(why_not(at, on_the_shelf), damaged));
  *place.there = good;
  place.there->certificate_size = 5000;
  CHECK(has(why_not(at, on_the_shelf), damaged));
  *place.there = good;
  place.there->certificate_size -= 1;
  CHECK(has(why_not(at, on_the_shelf), damaged));
  *place.there = good;
  place.there->key[31] ^= std::byte{1};
  CHECK(has(why_not(at, on_the_shelf), damaged));
  CHECK_EQ(place.saves, 2);
}

TEST_CASE("web server https: requests one after another on a connection, and its end is said") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        secure_caller one(on.net);
        co_await one.connect();
        co_await one.say(get("/porch"));
        const std::string first = co_await one.hear();
        CHECK(has(first, "\r\n\r\noff"));
        CHECK(!one.goodbye);
        co_await one.say(get("/porch") + get("/porch", "evil.example"));
        const std::string both = co_await one.hear();
        CHECK_EQ(count(both, "HTTP/1.1 200"), 1u);
        CHECK_EQ(count(both, "HTTP/1.1 421"), 1u); // over https as over http
        on.stop();
        (void)co_await one.hear();
        CHECK(one.goodbye);
      },
      kept);
  CHECK(at.ended - at.stopped < 1_s);
}

TEST_CASE("web server https: at the end an open request gets its answer, and a handshake none") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        secure_caller asks_much(on.net);
        caller silent(on.net);
        co_await asks_much.connect();
        (void)co_await silent.connect();
        co_await asks_much.say(get("/think"));
        (void)co_await on.sleep(1_s);
        on.stop();
        (void)co_await silent.hear(500_ms);
        CHECK(silent.closed);
        const std::string answer = co_await asks_much.hear(3_s);
        CHECK(has(answer, "thought"));
        CHECK(asks_much.goodbye);
      },
      kept);
  CHECK(!at.home.stopped);
  CHECK(at.ended - at.stopped < 2_s);
}

TEST_CASE("web server https: who shakes no hands, or speaks no TLS, costs a connection alone") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller silent(on.net);
        (void)co_await silent.connect();
        const auto start = on.net.loop().now();
        (void)co_await silent.hear(1_min);
        CHECK(silent.closed);
        CHECK(on.net.loop().now() - start >= 10_s); // times::head
        CHECK(on.net.loop().now() - start < 11_s);
        for (int i = 0; i < 200; ++i) {
          const std::string noise = co_await answer_to(on.net, "\x01\x02\x03\x04\x05 no TLS");
          CHECK(!has(noise, "HTTP"));
        }
        on.got.push_back(co_await asks(on, certificate_in(file_of(on.net))));
        on.stop();
      },
      kept);
  REQUIRE(at.got.size() == 1u);
  CHECK_EQ(at.got[0], "off");
}

TEST_CASE("web server https: who asks over plain HTTP is told to write https, and gets no page") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        for (int i = 0; i < 200; ++i)
          on.got.push_back(co_await answer_to(on.net, get("/porch")));
        caller waits(on.net); // it goes on only when the server hangs up, or it does itself
        (void)co_await waits.connect();
        (void)co_await waits.say("G");
        const std::string told = co_await waits.hear(1_min);
        CHECK(waits.closed);
        CHECK(told == on.got[0]);
        on.got.push_back(co_await asks(on, certificate_in(file_of(on.net))));
        on.stop();
      },
      kept);
  REQUIRE(at.got.size() == 201u);
  CHECK_EQ(at.got[0], "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\n"
                      "Content-Length: 61\r\nConnection: close\r\n\r\n"
                      "This server speaks https: write https:// before the address.\n");
  CHECK_EQ(at.got[199], at.got[0]);
  CHECK_EQ(at.got[200], "off");
}

TEST_CASE("web server https: over the limit a connection is closed, and the next one is served") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        {
          secure_caller one(on.net);
          co_await one.connect();
          caller other(on.net);
          (void)co_await other.connect();
          const std::string nothing = co_await other.hear();
          CHECK(other.closed);
          CHECK(nothing.empty());
        }
        (void)co_await on.sleep(1_s);
        on.got.push_back(co_await asks(on, certificate_in(file_of(on.net))));
        on.stop();
      },
      kept, web::limits{.connections = 1});
  REQUIRE(at.got.size() == 1u);
  CHECK_EQ(at.got[0], "off");
}

TEST_CASE("web server https: the file of a key is read as it was written, and no other bytes are") {
  using namespace web::detail;
  own_identity who;
  random::seeded_source chance(7);
  who.make({}, random::entropy_ref(chance));
  web::kept_identity value;
  who.to_keep(value);
  std::array<std::byte, most_identity_file> room;
  const auto bytes = file_of_identity(value, room);
  const auto read = identity_of_file(bytes);
  REQUIRE(read.state == file_state::good);
  CHECK(read.value.key == value.key);
  CHECK(read.value.names == value.names);
  CHECK(read.value.certificate == value.certificate);
  CHECK_EQ(read.value.certificate_size, value.certificate_size);
  // Cut anywhere, and with any byte changed.
  for (std::size_t size = 0; size < bytes.size(); ++size) {
    const std::vector<std::byte> cut(bytes.begin(), bytes.begin() + static_cast<long>(size));
    CHECK(identity_of_file(cut).state == file_state::damaged);
  }
  std::vector<std::byte> changed(bytes.begin(), bytes.end());
  for (std::size_t i = 0; i < changed.size(); ++i) {
    changed[i] ^= std::byte{0x10};
    CHECK(identity_of_file(changed).state ==
          (i < identity_mark.size() ? file_state::foreign : file_state::damaged));
    changed[i] ^= std::byte{0x10};
  }
}

TEST_CASE("web server https: a certificate that has run out is made anew, with the same key") {
  using namespace web::detail;
  random::seeded_source chance(8);
  own_identity first;
  first.make({}, random::entropy_ref(chance));
  web::kept_identity value;
  first.to_keep(value);
  const std::int64_t last = x509::parse(first.certificate())->not_after;
  own_identity second, third;
  CHECK(second.take(value, {}, last));
  CHECK(second.take(value, {}, std::nullopt));
  CHECK(!third.take(value, {}, last + 1));
  third.make({}, random::entropy_ref(chance));
  CHECK(third.key().public_key() == first.key().public_key());
  CHECK(!std::ranges::equal(third.certificate(), first.certificate()));
}

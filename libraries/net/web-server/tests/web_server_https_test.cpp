// web::serve over https on a made-up network: who believes it, what it keeps, what it does with
// a kept key that is not good, and its end.
#include "secure_caller.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/stream.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/password.hpp>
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
  REQUIRE(at.net.told().size() == 3u);
  const auto known = certificate_in(file_of(at.net));
  std::string whole(x509_crypto::fingerprint(known).view());
  CHECK_EQ(at.net.told()[0],
           "its certificate is its own, so browsers ask before they trust it: SHA-256 " + whole);
  // As Edge writes it.
  std::erase(whole, ':');
  std::ranges::transform(whole, whole.begin(), [](char c) {
    return c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
  });
  REQUIRE(whole.size() == 64u);
  CHECK_EQ(at.net.told()[1], "in a browser's details of the certificate it begins with " +
                                 whole.substr(0, 8) + " and ends with " + whole.substr(56));
  CHECK_EQ(at.net.told()[2], "serving on https://127.0.0.1:8080/porch");
}

TEST_CASE(
    "web server https: with a password, a browser that signed in once gets in by its cookie") {
  scene at;
  const web::password locked{.kept = web::kept_in("house.password")};
  play(
      at,
      [](scene& on) -> task<void> {
        secure_caller browser(on.net);
        co_await browser.connect();
        const auto& file = on.net.files()["house.password"].bytes;
        const std::string password(reinterpret_cast<const char*>(file.data()), 14);
        const auto says = [](std::string_view line, std::string_view fields) {
          return std::string(line) + "\r\nHost: localhost:8080\r\n" + std::string(fields) + "\r\n";
        };
        co_await browser.say(says("GET /porch HTTP/1.1", ""));
        on.got.push_back(co_await browser.hear());
        const std::string body = "name=owner&password=" + password;
        co_await browser.say(
            says("POST /?vtr-password-form-8d2f41c6 HTTP/1.1",
                 "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
                     std::to_string(body.size()) + "\r\n") +
            body);
        on.got.push_back(co_await browser.hear());
        const std::size_t from = on.got[1].find("Set-Cookie: ") + 12;
        const std::string cookie = on.got[1].substr(from, on.got[1].find(';', from) - from);
        co_await browser.say(says("GET /porch HTTP/1.1", "Cookie: " + cookie + "\r\n"));
        on.got.push_back(co_await browser.hear());
        // The name without its prefix is not enough: another host's page could have set it.
        co_await browser.say(says("GET /porch HTTP/1.1", "Cookie: " + cookie.substr(7) + "\r\n"));
        on.got.push_back(co_await browser.hear());
        on.stop();
      },
      kept, locked, web::from_everywhere{});
  REQUIRE(at.got.size() == 4u);
  CHECK(at.got[0].starts_with("HTTP/1.1 403 "));
  CHECK(at.got[1].starts_with("HTTP/1.1 303 "));
  CHECK(has(at.got[1], "\r\nSet-Cookie: __Host-vtr-8080="));
  CHECK(has(at.got[1], "; Path=/; Max-Age=34560000; HttpOnly; SameSite=Lax; Secure\r\n"));
  CHECK(at.got[2].ends_with("off"));
  CHECK(at.got[3].starts_with("HTTP/1.1 403 "));
  REQUIRE(at.net.told().size() == 4u);
  CHECK(at.net.told()[2].starts_with("the password is "));
}

TEST_CASE("web server https: signing in leads to the longest address, or to the first page") {
  scene at;
  static const std::string longest = "/" + std::string(web::detail::most_own_path - 1, 'a');
  play(
      at,
      [](scene& on) -> task<void> {
        for (const std::string& target : {longest, longest + "a"}) {
          secure_caller browser(on.net);
          co_await browser.connect();
          const auto& file = on.net.files()["house.password"].bytes;
          const std::string body = "to=" + target + "&password=" +
                                   std::string(reinterpret_cast<const char*>(file.data()), 14);
          co_await browser.say("POST /?vtr-password-form-8d2f41c6 HTTP/1.1\r\n"
                               "Host: localhost:8080\r\nConnection: close\r\n"
                               "Content-Type: application/x-www-form-urlencoded\r\n"
                               "Content-Length: " +
                               std::to_string(body.size()) + "\r\n\r\n" + body);
          on.got.push_back(co_await browser.hear());
        }
        on.stop();
      },
      kept, web::password{.kept = web::kept_in("house.password")});
  REQUIRE(at.got.size() == 2u);
  for (const std::string& answer : at.got) {
    CHECK(answer.starts_with("HTTP/1.1 303 "));
    CHECK(has(answer, "\r\nSet-Cookie: __Host-vtr-8080="));
    CHECK(has(answer, "\r\nConnection: close\r\n"));
  }
  CHECK(has(at.got[0], "\r\nLocation: " + longest + "\r\n"));
  CHECK(has(at.got[1], "\r\nLocation: /\r\n"));
  // A port of five digits is one more. What the server counts on is no less than what is sent.
  CHECK(at.got[0].find("\r\n\r\n") + 4 + 1 <= web::detail::longest_lead);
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
  REQUIRE(at.net.told().size() == 6u);
  CHECK(at.net.told()[0] != at.net.told()[3]);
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
  CHECK_EQ(at.net.told()[0], at.net.told()[3]);
}

TEST_CASE("web server https: the text of its path may be gone when it starts") {
  scene at;
  io::cancel_source stop;
  stop.request_cancel();
  for (const bool made_in_the_call : {false, true})
    net::run(at.net, [&](auto& net) {
      char place[] = "a-folder-with-a-long-name/one.key";
      const std::string folder = "another-folder-with-a-long-name/";
      task<void> later = web::serve<lamp_api>(
          net, at.home, stop.token(),
          web::https{.credentials = made_in_the_call ? web::kept_in(folder + "two.key")
                                                     : web::kept_in(place)});
      std::ranges::fill(place, 'x');
      return later;
    });
  CHECK_EQ(at.net.files().size(), 2u);
  CHECK(at.net.files().contains("a-folder-with-a-long-name/one.key"));
  CHECK(at.net.files().contains("another-folder-with-a-long-name/two.key"));
}

namespace {
// A machine on which another server has the file's lock, and writes the file: when this one asks
// for the lock, or, where locks keep nobody out, right behind its write.
struct rival : made_up_network {
  rival() : made_up_network({.seed = 2}) {} // else this one would make the same key as they
  std::vector<std::byte> theirs;
  int refusals = 0; // of the lock, at the first of which they write
  bool gives_lock_then = true;
  bool writes_last = false;
  int asked = 0, writes = 0;
  std::optional<secret_lock> lock_secret(std::string_view path) {
    if (++asked == 1 && !theirs.empty() && !writes_last)
      made_up_network::write_secret(path, theirs);
    if (asked <= refusals)
      return std::nullopt;
    return gives_lock_then ? made_up_network::lock_secret(path) : std::nullopt;
  }
  void write_secret(std::string_view path, std::span<const std::byte> bytes) {
    ++writes;
    made_up_network::write_secret(path, writes_last ? std::span<const std::byte>(theirs) : bytes);
  }
};
constexpr auto ends_at_once = [](scene_on<rival>& on) -> task<void> {
  on.stop();
  co_return;
};
} // namespace

TEST_CASE("web server https: of two that make the file at once, both have the key that is in it") {
  scene first;
  play(first, ask_once, kept);
  // They have written it when this one gets the lock, or while it waits for it.
  for (const int refusals : {0, 3}) {
    scene_on<rival> at;
    at.net.theirs = file_of(first.net);
    at.net.refusals = refusals;
    play(at, ends_at_once, kept);
    CHECK_EQ(at.net.writes, 0);
    CHECK(file_of(at.net) == file_of(first.net));
    CHECK_EQ(at.net.told()[0], first.net.told()[0]); // the fingerprint
  }
}

TEST_CASE("web server https: whoever writes the file last, what is in it is served") {
  scene first;
  play(first, ask_once, kept);
  scene_on<rival> at;
  at.net.theirs = file_of(first.net);
  at.net.writes_last = true;
  play(at, ends_at_once, kept);
  CHECK_EQ(at.net.writes, 1);
  CHECK_EQ(at.net.told()[0], first.net.told()[0]);
  // A server with other names: each has its own certificate then, and theirs is not this one's.
  scene_on<rival> other;
  other.net.theirs = file_of(first.net);
  other.net.writes_last = true;
  play(
      other,
      [](scene_on<rival>& on) -> task<void> {
        const std::string line = on.net.told().at(0);
        web::client web(on.net, {.exactly = line.substr(line.find("SHA-256"))});
        try {
          auto page = co_await web.get(address);
          on.got.emplace_back(co_await page.text());
        } catch (const vtr::failure& e) {
          on.got.emplace_back(e.what());
        }
        on.stop();
      },
      kept, web::called{"porch.example"});
  REQUIRE(other.got.size() == 1u);
  CHECK_EQ(other.got[0], "off"); // its certificate goes with its key
  CHECK(other.net.told()[0] != first.net.told()[0]);
  CHECK(file_of(other.net) == file_of(first.net));
}

TEST_CASE("web server https: who never gives the file's lock back keeps no server from starting") {
  scene_on<rival> at;
  at.net.gives_lock_then = false;
  const auto before = at.net.loop().now();
  play(at, ends_at_once, kept);
  CHECK_EQ(at.net.writes, 1);
  CHECK(!file_of(at.net).empty());
  const auto waited = at.ended - before;
  CHECK(waited >= 1900_ms);
  CHECK(waited <= 3_s);
  // A good file needs no lock.
  const int asked = at.net.asked;
  play(at, ends_at_once, kept);
  CHECK_EQ(at.net.asked, asked);
  CHECK_EQ(at.net.told()[0], at.net.told()[3]);
}

TEST_CASE("web server https: a client trusts the fingerprint as the server printed it") {
  scene at;
  const auto client = [](scene& on) -> task<void> {
    const std::string line = on.net.told().at(0);
    for (const std::string& text : {line.substr(line.find("SHA-256")),
                                    "SHA-256 " + std::string(95, '0').replace(2, 1, ":")}) {
      try {
        web::client web(on.net, {.exactly = text});
        auto page = co_await web.get(address);
        on.got.emplace_back(co_await page.text());
      } catch (const vtr::failure& e) {
        on.got.emplace_back(e.what());
      }
    }
    on.stop();
  };
  play(at, client, web::https{});
  REQUIRE(at.got.size() == 2u);
  CHECK_EQ(at.got[0], "off");
  CHECK(has(at.got[1], "whole: 32 pairs"));
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("web server https: nothing of its key stays on the stack") {
  scene made;
  play(made, ask_once, kept);
  const std::vector<std::byte> file = file_of(made.net), key = key_in(file);
  const auto left = [&key](auto work) {
    testing::own_stack stack;
    stack.run(work);
    return stack.holds(key) || stack.holds(std::span(key).first(16));
  };
  CHECK(left([&key] { // what is there is found
    volatile std::byte copy[32];
    std::ranges::copy(key, copy);
  }));
  CHECK(!left([&file] {
    web::detail::own_identity who;
    (void)who.take_file(file, {}, std::nullopt);
  }));
  CHECK(!left([&file] {
    web::detail::own_identity who;
    (void)who.take_file(file, {}, std::nullopt);
    web::detail::wiped<web::kept_identity> keep;
    who.to_keep(keep.value);
    web::detail::wiped<std::array<std::byte, web::detail::most_identity_file>> out;
    (void)web::detail::file_of_identity(keep.value, out.value);
  }));
  CHECK(!left([&file] {
    scene at;
    file_of(at.net) = file;
    io::cancel_source stop;
    stop.request_cancel();
    net::run(at.net,
             [&](auto& net) { return web::serve<lamp_api>(net, at.home, stop.token(), kept); });
  }));
}
#endif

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
  for (const char* no_name : {"porch example", "[", "]", "-", "a..b", "x:y:z", "[10.0.0.7]"})
    CHECK(
        has(why_not(at, web::https{}, web::called{no_name}), "neither a host name nor an address"));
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
  at.net.files()[std::string(key_file)].others_can_write = true;
  play(at, ask_once, kept);
  at.net.files()[std::string(key_file)].others_can_read = false;
  play(at, ask_once, kept);
  REQUIRE(at.net.told().size() == 15u);
  const auto said = [](std::string_view what) {
    return "house.key holds the server's key, and others on this machine can " + std::string(what) +
           " it: chmod 600 helps, or another owner or disk if that changes nothing";
  };
  CHECK_EQ(at.net.told()[3], said("read"));
  CHECK_EQ(at.net.told()[7], said("read and change"));
  CHECK_EQ(at.net.told()[11], said("change"));
  CHECK_EQ(at.got[3], "off");
}

TEST_CASE("web server https: what the system says that helps is told whole, a line at a time") {
  scene at;
  play(at, ask_once, kept);
  net::testing::made_up_file& file = at.net.files()[std::string(key_file)];
  file.others_can_read = true;
  const std::string command = "icacls \"" + std::string(400, 'x') + "\" /reset";
  file.mend = "To take that away, type:\n" + command + "\nthe last";
  play(at, ask_once, kept);
  const auto& told = at.net.told();
  REQUIRE(told.size() == 10u); // three lines for each start, and four
  CHECK_EQ(told[3], "house.key holds the server's key, and others on this machine can read it.");
  CHECK_EQ(told[4], "To take that away, type:");
  CHECK_EQ(told[5], command);
  CHECK_EQ(told[6], "the last");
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
  REQUIRE(at.net.told().size() == 6u);
  CHECK_EQ(at.net.told()[0], at.net.told()[3]);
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

namespace {
using looking = web::detail::first_look<sim::stream>;
struct until_both_came {
  sim::world& world;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) {
    world.after(time::milliseconds(1), [h] { h.resume(); });
  }
  void await_resume() const noexcept {}
};
task<void> speaks_plainly(sim::world& world, looking& in, sim::stream& client, io::arrival& said,
                          std::size_t& shown) {
  std::string asks = get("/porch");
  for (int i = 0; i < 2; ++i) { // two pieces
    auto out = lease::borrow(std::as_writable_bytes(std::span(asks)));
    out.commit(static_cast<std::uint32_t>(asks.size()));
    (void)co_await io::write_all(client, std::move(out), {}, io::flush);
  }
  co_await until_both_came{world};
  said = co_await in.wait();
  shown = in.data().size();
}
} // namespace

// When too many are told already, the connection goes as it is: with bytes unread, by a reset.
TEST_CASE("web server https: what came over plain HTTP is not left unread, whoever is told") {
  sim::world world(1);
  sim::io_backend devices(world);
  auto [ours, client] = sim::make_stream_pair(devices);
  std::optional<sim::stream> plain;
  looking in(std::move(ours), plain);
  auto said = io::arrival::data;
  std::size_t shown = 1;
  REQUIRE(world.run(speaks_plainly(world, in, client, said, shown)));
  CHECK(said == io::arrival::ended); // as TLS sees it
  CHECK_EQ(shown, 0u);
  in.close();
  REQUIRE(plain.has_value());
  CHECK(plain->data().empty());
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
  // A size that is not the file's, under a sum that is right.
  for (const std::uint32_t size : {value.certificate_size - 1, value.certificate_size + 1}) {
    for (std::size_t i = 0; i < 4; ++i)
      changed[identity_mark.size() + i] = static_cast<std::byte>(size >> (8 * i));
    const auto sum =
        crypto::sha256::hash(std::span<const std::byte>(changed).first(changed.size() - 32));
    std::ranges::copy(sum, changed.end() - 32);
    CHECK(identity_of_file(changed).state == file_state::damaged);
  }
}

TEST_CASE("web server https: the certificate is for a name under .local with the numbers to 9") {
  using namespace web::detail;
  random::seeded_source chance(9);
  const auto is_for = [](const own_identity& who, std::string_view host) {
    const auto certificate = x509::parse(who.certificate());
    const auto asked = x509::reference_identity::from_host(host);
    REQUIRE(certificate.has_value());
    REQUIRE(asked.has_value());
    return x509::match_host(*certificate, *asked).has_value();
  };
  own_identity who;
  const local_names lamp("lamp.local");
  who.make(lamp.all, random::entropy_ref(chance));
  CHECK(is_for(who, "lamp.local"));
  for (char number = '2'; number <= '9'; ++number)
    CHECK(is_for(who, std::string("lamp-") + number + ".local"));
  for (const std::string_view other :
       {"lamp-1.local", "lamp-10.local", "lamp2.local", "house.local"})
    CHECK(!is_for(who, other));
  // The longest name fits, with all its numbers.
  const std::string fifty(50, 'a'), whole = fifty + ".local";
  own_identity most;
  most.make(local_names(whole).all, random::entropy_ref(chance));
  CHECK(is_for(most, fifty + "-9.local"));
  // One that was kept for the name alone is made anew, once, with its key.
  const std::string_view alone[] = {"lamp.local"};
  own_identity before, after, again;
  before.make(alone, random::entropy_ref(chance));
  web::kept_identity value;
  before.to_keep(value);
  CHECK(!after.take(value, lamp.all, std::nullopt));
  after.make(lamp.all, random::entropy_ref(chance));
  CHECK(after.key().public_key() == before.key().public_key());
  after.to_keep(value);
  CHECK(again.take(value, lamp.all, std::nullopt));
}

TEST_CASE("web server https: names that leave no room for the numbers are refused") {
  using namespace web::detail;
  random::seeded_source chance(10);
  std::vector<std::string> texts;
  for (int i = 0; i < 15; ++i)
    texts.push_back(std::string(50, static_cast<char>('a' + i)) + ".example");
  std::vector<std::string_view> names(texts.begin(), texts.end());
  own_identity alone, with_name;
  alone.make(names, random::entropy_ref(chance));
  const std::string whole = std::string(50, 'z') + ".local";
  const local_names local(whole);
  names.insert(names.end(), local.all.begin(), local.all.end());
  try {
    with_name.make(names, random::entropy_ref(chance));
    CHECK(false);
  } catch (const invalid_argument& e) {
    CHECK(e.is(web::https_error::too_many_names));
  }
}

TEST_CASE("web server https: a connection carries as many requests as its client sends") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        secure_caller one(on.net);
        co_await one.connect();
        int answered = 0;
        for (int i = 0; i < 3000 && !one.goodbye; ++i) {
          co_await one.say(get("/porch"));
          const std::string said = co_await one.hear(1_ms);
          answered += said.ends_with("\r\n\r\noff") ? 1 : 0;
        }
        CHECK_EQ(answered, 3000);
        on.stop();
      },
      kept);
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

// How a server with a password reads a request, without a server: what counts as the password, the
// cookie and the form, and where the answer leads.
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/detail/own_password.hpp>
#include <vtr/web/detail/sign_in.hpp>
#include <vtr/web/detail/wiped.hpp>
#include <vtr/web/password_error.hpp>

using namespace vtr;
using web::detail::given;
using web::detail::own_password;
using web::detail::sign_in;

namespace {

std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }
std::string shown(const own_password& password) {
  const auto text = password.shown();
  return {text.data(), text.size()};
}

// A server at port 8080 whose password is k7qm-x3fd-9tz0.
constexpr std::string_view the_password = "k7qm-x3fd-9tz0";
struct door {
  sign_in who;
  explicit door(bool over_https = true, std::uint16_t port = 8080) {
    who.password.take_file(bytes(the_password));
    who.make_cookie(port, over_https);
  }
};

// A request's head, and what its strings lie in.
struct request {
  alloc::arena_memory memory;
  alloc::arena room{memory};
  std::string text;
  http::request_head head;
  explicit request(std::string_view fields, std::string_view line = "GET /porch HTTP/1.1")
      : text(std::string(line) + "\r\nHost: lamp.local:8080\r\n" + std::string(fields) + "\r\n") {
    http::head_parser parser;
    REQUIRE(parser.locate(text, {}) == http::head_state::complete);
    REQUIRE(parser.parse(text, {}, head, room) == http::head_state::complete);
  }
};

std::string base64(std::string_view text) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  unsigned held = 0, bits = 0;
  for (const char c : text) {
    held = held << 8 | static_cast<unsigned char>(c);
    for (bits += 8; bits >= 6; bits -= 6)
      out += digits[held >> (bits - 6) & 63];
  }
  if (bits != 0)
    out += digits[held << (6 - bits) & 63];
  while (out.size() % 4 != 0)
    out += '=';
  return out;
}
given by(const door& at, std::string_view fields) { return at.who.in_head(request(fields).head); }
given basic(const door& at, std::string_view pair) {
  return by(at, "Authorization: Basic " + base64(pair) + "\r\n");
}

// The name and value of the cookie that a right password gives, and all of its line.
std::string cookie_line(const door& at) {
  const request asks("");
  return std::string(at.who.answer(asks.head, given::nothing, given::right).cookie);
}
std::string cookie_pair(const door& at) {
  const std::string line = cookie_line(at);
  return line.substr(0, line.find(';'));
}
std::string page(const web::detail::sign_in_answer& answer) {
  std::string out;
  for (const std::string_view part : answer.body)
    out += part;
  return out;
}
bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

} // namespace

TEST_CASE("web server sign in: a new password is twelve characters that nobody confuses") {
  random::seeded_source chance(3);
  std::string seen;
  std::string last;
  for (int i = 0; i < 200; ++i) {
    own_password one;
    one.make(random::entropy_ref(chance));
    const std::string text = shown(one);
    REQUIRE(text.size() == 14u);
    CHECK_EQ(text[4], '-');
    CHECK_EQ(text[9], '-');
    CHECK(text != last);
    CHECK(one.is(text));
    seen += last = text;
  }
  // Each of the 32 can come, and no other.
  std::ranges::sort(seen);
  const auto rest = std::ranges::unique(seen);
  seen.erase(rest.begin(), rest.end());
  CHECK_EQ(seen, "-0123456789abcdefghjkmnpqrstvwxyz");
}

TEST_CASE("web server sign in: without random numbers there is no password") {
  struct {
    bool fill(std::span<std::byte>) noexcept { return false; }
  } nothing;
  own_password one;
  try {
    one.make(random::entropy_ref(nothing));
    CHECK(false);
  } catch (const io_failure& e) {
    CHECK(e.is(web::password_error::no_random_numbers));
  }
}

TEST_CASE("web server sign in: the password as people type it") {
  const door at;
  const auto& it = at.who.password;
  for (const char* typed : {"k7qm-x3fd-9tz0", "k7qmx3fd9tz0", "K7QM X3FD 9TZO", "k7qm-x3fd-9tzo",
                            " k7qm-x3fd-9tz0 ", "k-7-q-m-x3fd9tz0"})
    CHECK(it.is(typed));
  for (const char* typed : {"", "k7qm-x3fd-9tz", "k7qm-x3fd-9tz00", "k7qm-x3fd-9tz1",
                            "17qm-x3fd-9tz0", "k7qm-x3fd-9tzu", "k7qm\tx3fd9tz0", "k7qm_x3fd_9tz0"})
    CHECK(!it.is(typed));
  own_password ones;
  ones.take_file(bytes("11aa-bbcc-dd22\r\n"));
  CHECK(ones.is("iLaa-bbcc-dd22"));
  // Before there is one, nothing is right.
  CHECK(!own_password().is("0000-0000-0000"));
  CHECK(!own_password().is(""));
}

TEST_CASE("web server sign in: its file, and what is none") {
  const door at;
  std::array<std::byte, own_password::most_file> room;
  const auto file = at.who.password.to_file(room);
  CHECK(std::ranges::equal(file, bytes("k7qm-x3fd-9tz0\n")));
  own_password again;
  again.take_file(file);
  CHECK_EQ(shown(again), the_password);
  for (const std::string& text :
       {std::string(), std::string("\n"), std::string("k7qm-x3fd"), std::string("my password"),
        std::string("k7qm-x3fd-9tz0\nk7qm-x3fd-9tz0\n"), "k7qm-x3fd-9tz0" + std::string(51, '\n'),
        std::string("vtr https key 1\nthe key")}) {
    own_password one;
    try {
      one.take_file(bytes(text));
      CHECK(false);
    } catch (const malformed_data& e) {
      CHECK(e.is(web::password_error::not_a_password));
      CHECK(!has(e.what(), "k7qm"));
    }
  }
  // From a place, where the twelve characters stand as they are.
  own_password one;
  one.take(at.who.password.to_keep());
  CHECK_EQ(shown(one), the_password);
  web::kept_password wrong = at.who.password.to_keep();
  wrong.characters[11] = 'O';
  const auto refused = [&](const web::kept_password& kept) {
    try {
      one.take(kept);
    } catch (const malformed_data&) {
      return true;
    }
    return false;
  };
  CHECK(refused(wrong));
  CHECK(refused({}));
  CHECK_EQ(shown(one), the_password);
}

TEST_CASE("web server sign in: Basic, with any name (RFC 7617)") {
  const door at;
  CHECK(basic(at, ":k7qm-x3fd-9tz0") == given::right);
  CHECK(basic(at, "owner:k7qm-x3fd-9tz0") == given::right);
  CHECK(basic(at, "a-name-of-another-length:K7QMX3FD9TZ0") == given::right);
  CHECK(basic(at, std::string(500, 'n') + ":k7qm-x3fd-9tz0") == given::right);
  CHECK(basic(at, "owner:k7qm-x3fd-9tz1") == given::wrong);
  CHECK(basic(at, "k7qm-x3fd-9tz0:") == given::wrong);
  CHECK(basic(at, "k7qm-x3fd-9tz0") == given::wrong);    // no colon
  CHECK(basic(at, "a::k7qm-x3fd-9tz0") == given::wrong); // the first one ends the name
  CHECK(basic(at, "a:" + std::string(100, '-') + the_password.data()) == given::wrong);
  const std::string right = base64(":k7qm-x3fd-9tz0"); // 15 bytes, so without a pad
  CHECK(by(at, "authorization: BASIC   " + right + " \r\n") == given::right);
  for (const std::string& value :
       {std::string("Basic"), "Basic" + right, "Basic =" + right,
        "Basic " + right + "====", "Basic " + right.substr(1), "Basic " + right + "!!!!",
        "Basic " + right + ", Basic " + right})
    CHECK(by(at, "Authorization: " + value + "\r\n") != given::right);
  const std::string padded = base64("ab:k7qm-x3fd-9tz0"); // 17 bytes: one pad
  REQUIRE(padded.ends_with('=') && !padded.ends_with("=="));
  CHECK(by(at, "Authorization: Basic " + padded + "\r\n") == given::right);
  CHECK(by(at, "Authorization: Basic " + padded.substr(0, padded.size() - 1) + "\r\n") ==
        given::wrong);
  // Bits behind the last byte are zero (RFC 4648 3.5).
  std::string bits = padded;
  ++bits[bits.size() - 2];
  CHECK(by(at, "Authorization: Basic " + bits + "\r\n") == given::wrong);
  // Two of them are none, and another scheme is the program's own.
  const std::string line = "Authorization: Basic " + right + "\r\n";
  CHECK(by(at, line + line) == given::wrong);
  CHECK(by(at, "Authorization: Bearer k7qm-x3fd-9tz0\r\n") == given::nothing);
  CHECK(by(at, "") == given::nothing);
}

TEST_CASE("web server sign in: the cookie says that somebody knew the password") {
  const door at;
  const std::string pair = cookie_pair(at);
  CHECK(pair.starts_with("__Host-vtr-8080="));
  CHECK_EQ(pair.size(), std::string_view("__Host-vtr-8080=").size() + 64);
  CHECK_EQ(cookie_line(at).substr(pair.size()),
           "; Path=/; Max-Age=34560000; HttpOnly; SameSite=Lax; Secure");
  CHECK(!has(pair, "k7qm"));
  const auto with = [&](const std::string& value) { return by(at, "Cookie: " + value + "\r\n"); };
  CHECK(with(pair) == given::right);
  CHECK(with("theme=dark; " + pair + "; more=1") == given::right);
  CHECK(with("theme=dark;" + pair) == given::right);
  // Another port's program can have set one of this name and a longer path, which comes first.
  CHECK(with("__Host-vtr-8080=0; " + pair) == given::right);
  // An old one is no wrong password: a browser sends it by itself.
  std::string wrong = pair;
  wrong.back() = wrong.back() == '0' ? '1' : '0';
  for (const std::string& value :
       {wrong, pair.substr(0, pair.size() - 1), pair + "0", "x" + pair, pair.substr(7),
        std::string("__Host-vtr-8080="), std::string("__Host-vtr-8080"), std::string("="),
        "__Host-vtr-8080=" + std::string(the_password), std::string(";;; ;")})
    CHECK(with(value) == given::nothing);
  // The same after a restart, and another for another password or another port.
  CHECK_EQ(cookie_pair(door()), pair);
  CHECK(cookie_pair(door(true, 8081)).starts_with("__Host-vtr-8081="));
  sign_in other;
  other.password.take_file(bytes("k7qm-x3fd-9tz1"));
  other.make_cookie(8080, true);
  CHECK(other.in_head(request("Cookie: " + pair + "\r\n").head) == given::nothing);
  // Over http a browser would refuse the prefix and the word Secure.
  const std::string plain = cookie_line(door(false));
  CHECK(plain.starts_with("vtr-8080="));
  CHECK(!has(plain, "Secure"));
  CHECK(has(plain, "; HttpOnly; SameSite=Lax"));
}

TEST_CASE("web server sign in: a cookie or a field that is right suffices") {
  const door at;
  const std::string cookie = "Cookie: " + cookie_pair(at) + "\r\n";
  const std::string wrong = "Authorization: Basic " + base64(":x") + "\r\n";
  CHECK(by(at, cookie + wrong) == given::right);
  CHECK(by(at, wrong + cookie) == given::right);
  CHECK(by(at, wrong + "Cookie: a=b\r\n") == given::wrong);
}

TEST_CASE("web server sign in: whose cookie is not made yet lets nobody in") {
  const sign_in who;
  for (const char* fields :
       {"", "Cookie: =\r\n", "Cookie: \r\n", "Cookie: a=\r\n", "Authorization: Basic Og==\r\n",
        "Authorization: Basic OjAwMDAwMDAwMDAwMA==\r\n"})
    CHECK(who.in_head(request(fields).head) != given::right);
}

TEST_CASE("web server sign in: a form is a POST of its type") {
  const auto sends = [](std::string_view fields, std::string_view line = "POST / HTTP/1.1") {
    return sign_in::sends_form(request(fields, line).head);
  };
  CHECK(sends("Content-Type: application/x-www-form-urlencoded\r\n"));
  CHECK(sends("content-type: Application/X-WWW-Form-Urlencoded ; charset=UTF-8\r\n"));
  CHECK(!sends("Content-Type: application/json\r\n"));
  CHECK(!sends("Content-Type: application/x-www-form-urlencoded2\r\n"));
  CHECK(!sends(""));
  CHECK(!sends("Content-Type: application/x-www-form-urlencoded\r\n", "PUT / HTTP/1.1"));
}

TEST_CASE("web server sign in: the password in a form") {
  const door at;
  const auto in = [&](std::string_view body) { return at.who.in_form(body); };
  CHECK(in("password=k7qm-x3fd-9tz0") == given::right);
  CHECK(in("name=owner&password=K7QM+x3fd+9tzo") == given::right);
  CHECK(in("password=k7qm%2Dx3fd%2d9tz0&more=1") == given::right);
  CHECK(in("%70assword=k7qmx3fd9tz0") == given::right);
  CHECK(in("password=k7qm-x3fd-9tz1") == given::wrong);
  CHECK(in("password=") == given::wrong);
  CHECK(in("password") == given::wrong);
  CHECK(in("password=k7qmx3fd9tz0%") == given::wrong);
  CHECK(in("password=wrong&password=k7qmx3fd9tz0") == given::wrong); // the first one counts
  CHECK(in("password=" + std::string(2000, 'k')) == given::wrong);
  CHECK(in("") == given::nothing);
  CHECK(in("&&=&") == given::nothing);
  CHECK(in("name=password&passwords=k7qmx3fd9tz0&Password=k7qmx3fd9tz0") == given::nothing);
}

TEST_CASE("web server sign in: the right password leads to the address that was opened") {
  const door at;
  const auto leads = [&](std::string_view target) {
    http::request_head head; // http refuses some of these before they come here
    head.method = "POST";
    head.target = target;
    const auto answer = at.who.answer(head, given::nothing, given::right);
    CHECK_EQ(answer.status, 303);
    CHECK(!answer.cookie.empty());
    return std::string(answer.location);
  };
  for (const char* here : {"/", "/porch", "/porch?room=2&x=//y", "/a//b", "/%2f/evil.example"})
    CHECK_EQ(leads(here), here);
  CHECK_EQ(leads("/" + std::string(1023, 'a')).size(), 1024u);
  // What a browser reads as the address of another website, and what is no path.
  for (const std::string& elsewhere :
       {std::string("//evil.example"), std::string("/\\evil.example"),
        std::string("http://evil.example/"), std::string("*"), "/" + std::string(1024, 'a')})
    CHECK_EQ(leads(elsewhere), "/");
  for (const char* odd : {"", "/\t/evil.example", "/ ", "/a\x7f", "/\xc3\xa4", "porch"})
    CHECK(!web::detail::is_own_path(odd));
}

TEST_CASE("web server sign in: a browser gets a page, and a program a text") {
  const door at;
  const auto asked = [&](std::string_view fields, given head = given::nothing,
                         given form = given::nothing,
                         std::string_view line = "GET /porch HTTP/1.1") {
    const request asks(fields, line);
    const auto answer = at.who.answer(asks.head, head, form);
    CHECK_EQ(answer.status, 403);
    CHECK(answer.location.empty());
    CHECK(answer.cookie.empty());
    return std::string(answer.type) + "|" + page(answer);
  };
  constexpr std::string_view browser =
      "Accept: text/html,application/xhtml+xml;q=0.9,*/*;q=0.8\r\n";
  const std::string first = asked(browser);
  CHECK(first.starts_with("text/html; charset=utf-8|<!doctype html>"));
  CHECK(has(first, "<h1>lamp.local asks for its password</h1><p>Whoever set it up has it"));
  CHECK(has(first, "<form method=post>"));
  CHECK(has(first, "name=password type=password required"));
  for (const std::string& wrong :
       {asked(browser, given::wrong),
        asked(browser, given::nothing, given::wrong, "POST /a HTTP/1.1")}) {
    CHECK(has(wrong, "role=alert>That is not the password."));
    CHECK(!has(wrong, "Whoever set it up"));
    CHECK(has(wrong, "<form method=post>"));
  }
  // A form of the program's, whose address may be none to open.
  CHECK(has(asked(browser, given::nothing, given::nothing, "POST /porch/on HTTP/1.1"),
            "<form method=post action='/'>"));
  for (const char* program : {"", "Accept: */*\r\n", "Accept: application/json\r\n"}) {
    const std::string text = asked(program);
    CHECK(text.starts_with("text/plain; charset=utf-8|This server asks for its password"));
    CHECK(has(text, "-u :PASSWORD"));
    CHECK(has(asked(program, given::wrong), "|That is not the password.\n"));
  }
  CHECK(!has(first, "k7qm"));
}

TEST_CASE("web server sign in: the page names the host that was asked for, if it is a plain one") {
  const door at;
  const auto heading = [&](std::string_view host) {
    http::request_head head;
    head.method = "GET";
    head.target = "/";
    head.host = host;
    const http::field accept{"Accept", "text/html"};
    head.fields = &accept;
    head.field_count = 1;
    const std::string all = page(at.who.answer(head, given::nothing, given::nothing));
    const std::size_t from = all.find("<h1>") + 4;
    return all.substr(from, all.find(" asks for") - from);
  };
  CHECK_EQ(heading("lamp-2.local:8080"), "lamp-2.local");
  CHECK_EQ(heading("192.0.2.7"), "192.0.2.7");
  CHECK_EQ(heading("[fd00::7]:8080"), "[fd00::7]");
  CHECK_EQ(heading("[fd00::7]"), "[fd00::7]");
  for (const std::string& odd : {std::string(), std::string(":8080"), std::string("<b>"),
                                 std::string("a&b"), std::string("a'b"), std::string(65, 'a')})
    CHECK_EQ(heading(odd), "This server");
}

TEST_CASE("web server sign in: its lines") {
  const door at;
  CHECK_EQ(web::detail::password_line(at.who.password, {}).view(),
           "the password is k7qm-x3fd-9tz0");
  CHECK_EQ(web::detail::password_line(at.who.password, "lamp.password").view(),
           "the password is k7qm-x3fd-9tz0. It stays in lamp.password");
  CHECK_EQ(web::detail::password_place_line("lamp.password").view(),
           "the password is in lamp.password");
  const auto phone = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 7));
  CHECK_EQ(web::detail::wrong_password_line(phone, 0).view(),
           "a wrong password came from 192.0.2.7");
  CHECK_EQ(web::detail::wrong_password_line(io::ipv6_address::loopback(), 40).view(),
           "a wrong password came from ::1 (and 40 more before)");
  CHECK_EQ(web::detail::wrong_password_line(std::nullopt, 0).view(), "a wrong password came in");
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("web server sign in: nothing of the password stays on the stack") {
  constexpr std::string_view whole = "k7qmx3fd9tz0";
  const std::string pair = "Authorization: Basic " + base64("a:k7qmx3fd9tz0") + "\r\n";
  const request asks(pair);
  const auto left = [&](auto work) {
    testing::own_stack stack;
    stack.run(work);
    return stack.holds(bytes(whole).first(8));
  };
  CHECK(left([&] { // what is there is found
    volatile char copy[12];
    std::ranges::copy(whole, copy);
  }));
  CHECK(!left([&] { (void)door().who.in_head(asks.head); }));
  CHECK(!left([&] { (void)door().who.in_form("password=k7qmx3fd9tz0"); }));
  CHECK(!left([&] {
    const door at;
    own_password again;
    web::detail::wiped<std::array<std::byte, own_password::most_file>> room;
    again.take_file(at.who.password.to_file(room.value));
  }));
}
#endif

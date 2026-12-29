// The start of a connection (startup.hpp), against a made-up server and against servers that lie.
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vtr/postgres/startup.hpp>
#include <vtr/postgres/testing/made_up_database.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using std::string_literals::operator""s;
using std::string_view_literals::operator""sv;
using next = postgres::startup::next;
using postgres::error;
using postgres::identity;
using postgres::scram_keys;
using postgres::startup;
using postgres::testing::made_up_database;
using postgres::testing::server_side;
using postgres::testing::whole_number;

namespace {
constexpr postgres::sign_in::nonce our_nonce{std::byte{1}, std::byte{2}};
constexpr identity shop{.user = "shop", .password = "secret", .database = "goods"};

std::string to_send(const startup& begin) {
  return {reinterpret_cast<const char*>(begin.to_send().data()), begin.to_send().size()};
}
// One message of the server's.
next hear(startup& begin, char kind, std::string_view body) {
  const auto got = begin.take(kind, std::as_bytes(std::span(body)));
  if (got != next::work)
    return got;
  while (!begin.derive(1000)) {
  }
  return next::send;
}
// The whole start; `ready`, or `failed`.
next start(startup& begin, server_side& server) {
  std::string bytes = server.take(to_send(begin));
  while (!bytes.empty()) {
    const auto head = postgres::read_head(std::as_bytes(std::span(bytes)));
    const next got = hear(begin, head->kind, std::string_view(bytes).substr(5, head->size - 5));
    if (got == next::failed || got == next::ready)
      return got;
    bytes.erase(0, head->size);
    if (got == next::send)
      bytes += server.take(to_send(begin));
  }
  return next::receive;
}
// What a start with this password comes to.
struct ending {
  next how;
  error why;
};
ending with_password(std::string_view password, std::string_view servers,
                     bool trusts_any_server = false) {
  made_up_database knows;
  knows.user = "shop";
  knows.password = servers;
  server_side server(knows);
  scram_keys keys;
  identity who = shop;
  who.password = password;
  who.trusts_any_server = trusts_any_server;
  startup begin(who, keys, our_nonce);
  const next how = start(begin, server);
  return {how, begin.why()};
}
std::string auth(std::uint32_t what, std::string_view more = {}) {
  return whole_number(what, 4) + std::string(more);
}
} // namespace

TEST_CASE("postgres: a connection starts with the password, or without when nobody asks") {
  CHECK(with_password("secret", "secret").how == next::ready);
  CHECK(with_password("", "").how == next::ready);
  // There is a password and the server does not ask: whoever answers may be anybody.
  const auto unproven = with_password("secret", "");
  CHECK(unproven.how == next::failed);
  CHECK(unproven.why == error::server_unproven);
  CHECK(with_password("secret", "", true).how == next::ready);
  CHECK(with_password("secret", "secret", true).how == next::ready);
  const auto wrong = with_password("Secret", "secret");
  CHECK(wrong.how == next::failed);
  CHECK(wrong.why == error::wrong_password);
  const auto none = with_password("", "secret");
  CHECK(none.how == next::failed);
  CHECK(none.why == error::wrong_password);
}

TEST_CASE("postgres: the greeting names the user, the database and the program") {
  scram_keys keys;
  identity who = shop;
  who.program = "till";
  const startup begin(who, keys, our_nonce);
  CHECK_EQ(to_send(begin).substr(4),
           "\0\3\0\0user\0shop\0database\0goods\0application_name\0till\0client_encoding\0UTF8\0"
           "standard_conforming_strings\0on\0\0"sv);
  CHECK_EQ(to_send(begin).size(), static_cast<unsigned char>(to_send(begin)[3]));
  CHECK(startup::valid(shop));
  CHECK(!startup::valid({.user = "", .password = "", .database = "a"}));
  CHECK(!startup::valid({.user = "a", .password = "", .database = ""}));
  CHECK(!startup::valid({.user = "a\0b"sv, .password = "", .database = "a"}));
  const std::string longest(256, 'x'), longer(257, 'x');
  CHECK(startup::valid({.user = longest, .password = "", .database = longest, .program = longest}));
  CHECK(!startup::valid({.user = "a", .password = "", .database = longer}));
  const startup full({longest, "", longest, longest}, keys, our_nonce);
  CHECK(full.to_send().size() > 3 * 256);
}

TEST_CASE("postgres: the server's words and the key for giving up are kept") {
  made_up_database knows;
  knows.user = "somebody";
  server_side server(knows);
  scram_keys keys;
  startup refused(shop, keys, our_nonce);
  const std::string said = server.take(to_send(refused)); // which words() looks into
  CHECK(hear(refused, 'E', std::string_view(said).substr(5)) == next::failed);
  CHECK_EQ(refused.words().code, "28000"sv);

  knows.user = "shop";
  server_side good(knows);
  identity unasked = shop;
  unasked.password = {};
  startup begin(unasked, keys, our_nonce);
  REQUIRE(start(begin, good) == next::ready);
  REQUIRE(begin.key().has_value());
  CHECK_EQ(begin.key()->process, 1234u);
  CHECK_EQ(begin.key()->secret, 5678u);
  const auto cancel = postgres::cancel_message(*begin.key());
  const auto expected = "\0\0\0\x10\x04\xd2\x16\x2e\0\0\x04\xd2\0\0\x16\x2e"sv;
  CHECK_EQ(std::string_view(reinterpret_cast<const char*>(cancel.data()), cancel.size()), expected);
}

TEST_CASE("postgres: the password is given to nobody who asks for it as it is") {
  for (const std::uint32_t what : {2u, 3u, 5u, 7u, 9u}) {
    scram_keys keys;
    startup begin(shop, keys, our_nonce);
    CHECK(hear(begin, 'R', auth(what, "salt")) == next::failed);
    CHECK(begin.why() == error::sign_in_unsupported);
    CHECK(begin.to_send().empty());
  }
  scram_keys keys;
  startup begin(shop, keys, our_nonce);
  CHECK(hear(begin, 'R', auth(10, "SCRAM-SHA-256-PLUS\0\0"sv)) == next::failed);
  CHECK(begin.why() == error::sign_in_unsupported);
}

TEST_CASE("postgres: a server that began to prove itself has to finish") {
  constexpr auto asks = "SCRAM-SHA-256\0\0"sv;
  const auto after = [&](int steps, char kind, const std::string& body) {
    scram_keys keys;
    startup begin(shop, keys, our_nonce);
    if (steps > 0)
      CHECK(hear(begin, 'R', auth(10, asks)) == next::send);
    if (steps > 1)
      CHECK(hear(begin, 'R', auth(11, "r=AQIAAAAAAAAAAAAAAAAAx,s=AAAA,i=2")) == next::send);
    CHECK(hear(begin, kind, body) == next::failed);
    return begin.why();
  };
  CHECK(after(1, 'R', auth(0)) == error::server_unproven);
  CHECK(after(2, 'R', auth(0)) == error::server_unproven);
  CHECK(after(2, 'R', auth(12, "v=AAAA")) == error::server_unproven);
  // Steps that are left out or come twice.
  CHECK(after(0, 'R', auth(11, "r=x,s=AAAA,i=2")) == error::broken_protocol);
  CHECK(after(0, 'R', auth(12, "v=AAAA")) == error::broken_protocol);
  CHECK(after(1, 'R', auth(12, "v=AAAA")) == error::broken_protocol);
  CHECK(after(1, 'R', auth(10, asks)) == error::broken_protocol);
  CHECK(after(1, 'R', auth(11, "r=x,s=AAAA,i=2")) == error::broken_protocol);
  CHECK(after(0, 'Z', "I") == error::broken_protocol);
  CHECK(after(0, 'K', whole_number(1)) == error::broken_protocol);
  CHECK(after(0, 'T', "") == error::broken_protocol);
  CHECK(after(0, 'R', "too") == error::broken_protocol);
  CHECK(after(0, 'R', auth(0, "more")) == error::broken_protocol);
  CHECK(after(0, 'R', auth(10, "no end")) == error::broken_protocol);
  CHECK(after(0, 'E', "no end") == error::broken_protocol);

  CHECK(after(0, 'S', "client_encoding\0LATIN1\0"s) == error::broken_protocol);
  CHECK(after(0, 'S', "standard_conforming_strings\0off\0"s) == error::broken_protocol);

  scram_keys keys;
  identity unasked = shop;
  unasked.password = {};
  startup begin(unasked, keys, our_nonce);
  CHECK(hear(begin, 'N', "") == next::receive);
  CHECK(hear(begin, 'R', auth(0)) == next::receive);
  CHECK(hear(begin, 'S', "a\0b\0"sv) == next::receive);
  CHECK(hear(begin, 'Z', "T") == next::failed);
}

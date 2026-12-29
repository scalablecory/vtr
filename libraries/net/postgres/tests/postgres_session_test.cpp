// Statements on one connection (session.hpp), against a made-up server and against messages that
// no server sends.
#include "server_bytes.hpp"
#include "talk.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include <vtr/postgres/session.hpp>
#include <vtr/postgres/testing/made_up_database.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace talk;
using std::string_view_literals::operator""sv;
using event = session::event;
using postgres::error;
using postgres::testing::given_values;
using postgres::testing::made_up_database;
using postgres::testing::reply;
using postgres::testing::server_side;
using postgres::testing::whole_number;

namespace {
struct product {
  std::int64_t id;
  std::string_view name;
};
constexpr auto by_id = "select id, name from products where id = $1"sv;
constexpr auto below = "select id, name from products where id < $1"sv;
constexpr auto add = "insert into orders values ($1)"sv;

struct shop {
  made_up_database knows;
  server_side server{knows};
  session line;

  explicit shop(std::uint64_t names = 0x1000) : line(names) {
    const auto lamp = [](std::int64_t id) -> reply::row {
      return {whole_number(id), "lamp " + std::to_string(id)};
    };
    knows.on(std::string(by_id), {{"id", 20}, {"name", 25}}, [=](const given_values& given) {
      return given.whole(0) < 10 ? reply::of({lamp(given.whole(0))}) : reply::of({});
    });
    knows.on(std::string(below), {{"id", 20}, {"name", 25}}, [=](const given_values& given) {
      std::vector<reply::row> rows;
      for (std::int64_t id = 0; id < given.whole(0); ++id)
        rows.push_back(lamp(id));
      return reply::of(rows);
    });
    knows.on(std::string(add), {}, [](const given_values& given) {
      return given.whole(0) == 1 ? reply::refuse("23505", "it is there", "orders_pkey")
                                 : reply::done("INSERT 0 1");
    });
    talk::greet(server);
  }
  template <class T>
  std::optional<event> say(asked<T>& one) {
    return hear_all<T>(line, server.take(sent(line, one)));
  }
};
std::tuple<std::int64_t> number(std::int64_t value) { return {value}; }
std::string message(char kind, std::string_view body) { return server_side::message(kind, body); }
// What comes for a statement without rows that is new to the connection, up to its run.
const std::string prepared_and_bound =
    message('1', "") + message('t', whole_number(0, 2)) + message('n', "") + message('2', "");
} // namespace

TEST_CASE("postgres: a statement is prepared once, and its columns are asked for once") {
  shop here;
  asked<product> first(by_id, number(7));
  const std::string whole = sent(here.line, first);
  CHECK(whole.contains(by_id));
  CHECK(!hear_all<product>(here.line, here.server.take(whole)));
  REQUIRE(first.over);
  REQUIRE(first.as_rows().size() == 1);
  CHECK_EQ(first.as_rows()[0].name, "lamp 7"sv);
  CHECK_EQ(first.touched, 1u);

  asked<product> second(by_id, number(8));
  const std::string shorter = sent(here.line, second);
  CHECK(!shorter.contains("select"));
  CHECK(!hear_all<product>(here.line, here.server.take(shorter)));
  REQUIRE(second.as_rows().size() == 1);
  CHECK_EQ(second.as_rows()[0].id, 8);
  // One with another type for its value is another statement.
  asked<product> narrow(by_id, std::tuple<std::int32_t>(8));
  CHECK(sent(here.line, narrow).contains(by_id));
  // And so is one whose text has the same hash by chance.
  asked<product> other(below, number(8));
  other.said.hash = second.said.hash;
  CHECK(sent(here.line, other).contains(below));
  while (here.line.give_up() != nullptr) {
  }
}

TEST_CASE("postgres: many statements on their way are answered in their order, each by itself") {
  shop here;
  asked<product> ask_first(by_id, number(1));
  asked<product> ask_none(by_id, number(99));
  asked<void> refused(add, number(1));
  asked<product> ask_many(below, number(5));
  asked<void> added(add, number(2));
  std::string bytes;
  for (exchange* const one : {static_cast<exchange*>(&ask_first), static_cast<exchange*>(&ask_none),
                              static_cast<exchange*>(&refused), static_cast<exchange*>(&ask_many),
                              static_cast<exchange*>(&added)})
    bytes += sent(here.line, *one);
  CHECK_EQ(here.line.under_way(), 5u);
  std::vector<exchange*> order;
  std::string constraint;
  const auto end = hear(here.line, here.server.take(bytes), [&](session::taken got, auto body) {
    if (got.what == event::finished)
      order.push_back(got.whose);
    if (got.what == event::failed)
      constraint = here.line.words().constraint;
    if (got.what == event::row)
      (got.whose == &ask_first ? ask_first : ask_many).bodies.emplace_back(body);
  });
  CHECK(!end);
  CHECK(order == std::vector<exchange*>{&ask_first, &ask_none, &refused, &ask_many, &added});
  CHECK_EQ(ask_first.as_rows().size(), 1u);
  CHECK_EQ(ask_none.rows, 0u);
  CHECK(!ask_none.failure);
  CHECK(refused.failure == error::already_exists);
  CHECK_EQ(constraint, "orders_pkey");
  CHECK_EQ(ask_many.rows, 5u);
  CHECK_EQ(added.touched, 1u);
  CHECK(!added.failure);
  CHECK(!here.line.in_transaction());
}

TEST_CASE("postgres: a transaction starts with its first statement, and its end says how") {
  shop here;
  asked<void> first(add, number(2));
  first.begins = "begin";
  here.say(first);
  CHECK(!first.failure);
  CHECK_EQ(first.touched, 1u);
  CHECK(here.line.in_transaction());
  asked<void> wrong(add, number(1));
  here.say(wrong);
  CHECK(wrong.failure == error::already_exists);
  asked<void> later(add, number(3));
  here.say(later);
  CHECK(later.failure == error::transaction_failed);
  asked<void> commit("commit", std::tuple<>());
  commit.commits = true;
  here.say(commit);
  CHECK(!commit.failure);
  CHECK(commit.undone);
  CHECK(!here.line.in_transaction());

  asked<void> again(add, number(2));
  again.begins = "begin isolation level serializable";
  here.say(again);
  asked<void> good("commit", std::tuple<>());
  good.commits = true;
  here.say(good);
  CHECK(!good.undone);
  CHECK_EQ(here.knows.log.back(), "commit");

  // Back to a savepoint has the same tag, and undoes what it was told to.
  asked<void> back("rollback to a", std::tuple<>());
  sent(here.line, back);
  hear_all<void>(here.line, prepared_and_bound + message('C', "ROLLBACK\0"sv) + message('Z', "T"));
  CHECK(back.over);
  CHECK(!back.undone);
}

TEST_CASE("postgres: behind a pooler, one client's names never reach another's statement") {
  shop here;
  asked<product> mine(by_id, number(7));
  const std::string bytes = sent(here.line, mine);
  CHECK(bytes.contains("v0000000000001001\0"sv));
  hear_all<product>(here.line, here.server.take(bytes));
  // Another client prepares its first statement on a server's connection of its own, and is then
  // given ours.
  shop there(0x7000'0000'0000'0000);
  asked<product> first(below, number(3));
  there.say(first);
  asked<product> second(below, number(3));
  hear_all<product>(there.line, here.server.take(sent(there.line, second)));
  CHECK(second.bodies.empty());
  CHECK(second.failure.has_value());
  CHECK(second.again);
  asked<product> anew(below, number(3));
  hear_all<product>(there.line, here.server.take(sent(there.line, anew)));
  CHECK_EQ(anew.as_rows().size(), 3u);
}

TEST_CASE("postgres: an exchange that is sent once more forgets how it ended before") {
  shop here;
  asked<product> one(by_id, number(7));
  here.say(one);
  here.server.forget_statements();
  here.say(one);
  CHECK(one.again);
  CHECK(one.nothing_done);
  one.bodies.clear();
  here.say(one);
  CHECK(!one.again);
  CHECK(!one.nothing_done);
  CHECK(!one.failure);
  CHECK_EQ(one.rows, 1u);
  CHECK_EQ(one.as_rows().size(), 1u);
}

TEST_CASE("postgres: only a name that the server has lost is worth another try") {
  // The same codes behind BindComplete come out of the statement itself: a function may have
  // raised them, and the statement may have done something by then.
  for (const char* const code : {"26000", "0A000"}) {
    for (const bool behind_its_end : {false, true}) {
      shop here;
      asked<void> first(add, number(2));
      here.say(first);
      asked<void> one(add, number(3));
      sent(here.line, one);
      hear_all<void>(here.line,
                     message('2', "") + (behind_its_end ? message('C', "INSERT 0 1\0"sv) : "") +
                         server_side::error_message(code, "from inside") + message('Z', "I"));
      CHECK(one.over);
      CHECK(one.failure.has_value());
      CHECK(!one.again);
    }
  }
  // The first of a transaction: its BEGIN has run, so the transaction has failed.
  shop here;
  asked<void> known(add, number(2));
  here.say(known);
  here.server.forget_statements();
  asked<void> first(add, number(3));
  first.begins = "begin";
  here.say(first);
  CHECK(first.failure.has_value());
  CHECK(!first.again);
  CHECK(here.line.in_transaction());
}

TEST_CASE("postgres: a late refusal of an old name leaves the new one alone") {
  shop here;
  asked<product> first(by_id, number(7));
  here.say(first);
  here.server.forget_statements();
  asked<product> lost(by_id, number(7)), late(by_id, number(8));
  const std::string one = here.server.take(sent(here.line, lost));
  const std::string two = here.server.take(sent(here.line, late));
  hear_all<product>(here.line, one);
  asked<product> anew(by_id, number(7)); // prepares it under another name
  const std::string three = here.server.take(sent(here.line, anew));
  hear_all<product>(here.line, two);
  CHECK(late.again);
  hear_all<product>(here.line, three);
  CHECK_EQ(anew.as_rows().size(), 1u);
  asked<product> last(by_id, number(8));
  const std::string bytes = sent(here.line, last);
  CHECK(!bytes.contains(by_id));
  hear_all<product>(here.line, here.server.take(bytes));
  CHECK_EQ(last.as_rows().size(), 1u);
}

TEST_CASE("postgres: another reading of texts ends the connection") {
  const auto after = [](std::string_view setting) {
    session line(1);
    return hear_all<void>(line, message('S', setting));
  };
  CHECK(!after("client_encoding\0UTF8\0"sv));
  CHECK(after("client_encoding\0LATIN1\0"sv) == event::broken);
  CHECK(!after("standard_conforming_strings\0on\0"sv));
  CHECK(after("standard_conforming_strings\0off\0"sv) == event::broken);
  CHECK(!after("DateStyle\0ISO\0"sv));
  CHECK(after("DateStyle\0ISO"sv) == event::broken);
  CHECK(after("DateStyle\0ISO\0more"sv) == event::broken);
}

TEST_CASE("postgres: a statement that the server forgot is sent once more and prepared anew") {
  shop here;
  asked<product> first(by_id, number(7));
  here.say(first);
  here.server.forget_statements();
  asked<product> lost(by_id, number(7));
  asked<product> also_lost(by_id, number(8));
  std::string both = sent(here.line, lost);
  both += sent(here.line, also_lost);
  hear_all<product>(here.line, here.server.take(both));
  CHECK(lost.failure.has_value());
  CHECK(lost.again);
  CHECK(also_lost.again);
  asked<product> once_more(by_id, number(7));
  asked<product> behind(by_id, number(8));
  const std::string again = sent(here.line, once_more);
  const std::string shorter = sent(here.line, behind);
  CHECK(again.contains(by_id));
  CHECK(!shorter.contains(by_id));
  hear_all<product>(here.line, here.server.take(again + shorter));
  CHECK_EQ(once_more.as_rows().size(), 1u);
  CHECK_EQ(behind.as_rows().size(), 1u);
}

TEST_CASE("postgres: a plan whose columns changed is taken back and asked for again") {
  shop here;
  asked<product> first(by_id, number(7));
  here.say(first);
  asked<product> stale(by_id, number(7));
  sent(here.line, stale);
  const auto end = hear_all<product>(
      here.line, server_side::error_message("0A000", "cached plan must not change result type") +
                     server_side::message('Z', "I"));
  CHECK(!end);
  CHECK(stale.again);
  asked<product> anew(by_id, number(7));
  const std::string bytes = sent(here.line, anew);
  CHECK_EQ(bytes[0], 'C'); // the old name goes back
  CHECK(!hear_all<product>(here.line, here.server.take(bytes)));
  CHECK_EQ(anew.as_rows().size(), 1u);

  // Once more, and now the BEGIN in front of that fails, so the server passes over the Close: the
  // next one says it again.
  asked<product> stale_again(by_id, number(7));
  sent(here.line, stale_again);
  hear_all<product>(here.line, server_side::error_message("0A000", "cached plan must not change") +
                                   message('Z', "I"));
  asked<product> not_begun(by_id, number(7));
  not_begun.begins = "begin";
  CHECK(sent(here.line, not_begun).contains("C\0\0\0\x17Sv"sv));
  hear_all<product>(here.line,
                    server_side::error_message("53200", "out of memory") + message('Z', "I"));
  CHECK(not_begun.nothing_done);
  asked<product> closes(by_id, number(7));
  const std::string once_more = sent(here.line, closes);
  CHECK_EQ(once_more[0], 'C');
  CHECK(!hear_all<product>(here.line, here.server.take(once_more)));
  CHECK_EQ(closes.as_rows().size(), 1u);
  // The first use says the same of a feature that the server has not, and that does not pass.
  asked<void> first_use("listen_to_me()", std::tuple<>());
  sent(here.line, first_use);
  hear_all<void>(here.line, server_side::error_message("0A000", "not supported") +
                                server_side::message('Z', "I"));
  CHECK(first_use.failure == error::refused);
  CHECK(!first_use.again);
}

TEST_CASE("postgres: a statement that cannot be prepared is asked anew each time") {
  shop here;
  asked<product> wrong("select nothing", std::tuple<>());
  asked<product> behind("select nothing", std::tuple<>());
  std::string both = sent(here.line, wrong);
  both += sent(here.line, behind);
  hear_all<product>(here.line, here.server.take(both));
  CHECK(wrong.failure == error::wrong_statement);
  CHECK(!wrong.again);
  CHECK(wrong.words.contains("select nothing"));
  CHECK(behind.again); // its name was never made
  asked<product> third("select nothing", std::tuple<>());
  here.say(third);
  CHECK(third.failure == error::wrong_statement);
  // Nobody stood behind this one, so only its own refusal says that its name was never made.
  asked<product> fourth("select nothing", std::tuple<>());
  here.say(fourth);
  CHECK(fourth.failure == error::wrong_statement);
  CHECK(!fourth.again); // refused as a text, not as a name that nobody knows
  CHECK(fourth.words.contains("select nothing"));
}

TEST_CASE("postgres: rows that do not fit the program's type fail the statement, not the next") {
  shop here;
  asked<std::int64_t> one_value(by_id, number(7));
  hear(here.line, here.server.take(sent(here.line, one_value)),
       [&](session::taken got, std::string_view) {
         if (got.what == event::failed) {
           REQUIRE(here.line.misfit().has_value());
           CHECK(here.line.misfit()->why == postgres::detail::mismatch::what::number);
         }
         CHECK(got.what != event::row);
       });
  CHECK(one_value.failure == error::unlike_struct);
  // The same columns, known now, for a type that they fit, and then for the first one again.
  asked<product> good(by_id, number(7));
  here.say(good);
  CHECK_EQ(good.as_rows().size(), 1u);
  asked<std::int64_t> still_wrong(by_id, number(7));
  here.say(still_wrong);
  CHECK(still_wrong.failure == error::unlike_struct);
  asked<product> no_rows(add, number(5));
  here.say(no_rows);
  CHECK(no_rows.failure == error::unlike_struct);

  asked<product> only_one(below, number(3));
  only_one.one_row = true;
  here.say(only_one);
  CHECK(only_one.failure == error::too_many_rows);
  CHECK_EQ(only_one.bodies.size(), 1u);
  CHECK(!only_one.nothing_done); // it ran, and it may have been an insert
  // What the server refuses behind that is what counts: then nothing was kept.
  asked<product> refused(add, number(1));
  here.say(refused);
  CHECK(refused.failure == error::already_exists);
  CHECK(refused.nothing_done);
  asked<product> nobody_waits(below, number(3));
  const std::string bytes = here.server.take(sent(here.line, nobody_waits));
  nobody_waits.forget_rows();
  hear_all<product>(here.line, bytes);
  CHECK(nobody_waits.over);
  CHECK(nobody_waits.bodies.empty());
}

TEST_CASE("postgres: a missing value names its member") {
  shop here;
  here.knows.on("select id, name from old", {{"name", 25}, {"id", 20}},
                [](const given_values&) { return reply::of({{std::nullopt, whole_number(1)}}); });
  asked<product> holes("select id, name from old", std::tuple<>());
  std::string member;
  hear(here.line, here.server.take(sent(here.line, holes)), [&](session::taken got, auto) {
    if (got.what == event::failed)
      member = here.line.misfit()->member;
  });
  CHECK(holes.failure == error::null_value);
  CHECK_EQ(member, "name");
}

TEST_CASE("postgres: a transaction that fails at its very end leaves nothing that looks done") {
  // A constraint that is looked at with the commit: the error stands behind the command's end.
  shop here;
  asked<void> one(add, number(2));
  sent(here.line, one);
  using m = server_side;
  hear_all<void>(here.line,
                 m::message('1', "") + m::message('t', whole_number(0, 2)) + m::message('n', "") +
                     m::message('2', "") + m::message('C', "INSERT 0 1\0"sv) +
                     m::error_message("23503", "no such customer") + m::message('Z', "I"));
  CHECK(one.over);
  CHECK(one.failure == error::missing_reference);
}

TEST_CASE("postgres: the end of a connection says of whom it is known that nothing was done") {
  using m = server_side;
  const std::string shut = m::error_message("57P01", "shutting down", {}, "FATAL");
  {
    session line(1);
    CHECK(hear_all<void>(line, shut) == event::ended);
    CHECK_EQ(line.words().code, "57P01"sv);
  }
  {
    shop here;
    asked<void> one(add, number(2));
    asked<void> behind(add, number(3));
    sent(here.line, one);
    sent(here.line, behind);
    CHECK(hear_all<void>(here.line, shut) == event::ended);
    CHECK(one.failure == error::starting_up);
    CHECK(one.nothing_done);
    CHECK(!behind.failure);
    CHECK(!behind.nothing_done);
    CHECK(here.line.give_up() == &one);
    CHECK(here.line.give_up() == &behind);
    CHECK(here.line.give_up() == nullptr);
  }
  shop here;
  asked<void> one(add, number(2));
  here.say(one);
  asked<void> done(add, number(3));
  sent(here.line, done);
  CHECK(hear_all<void>(here.line, m::message('2', "") + m::message('C', "INSERT 0 1\0"sv) + shut) ==
        event::ended);
  CHECK(!done.failure); // it may have been kept
  CHECK(!done.nothing_done);
  CHECK(here.line.give_up() == &done);

  // Of a COMMIT nobody knows, whatever the reason; nor of any statement when the reason is not
  // that somebody ended the connection before the statement's end.
  const auto unsure = [&](bool commits, const std::string& last) {
    shop now;
    asked<void> it(commits ? "commit"sv : add, number(3));
    it.commits = commits;
    sent(now.line, it);
    CHECK(hear_all<void>(now.line, prepared_and_bound + last) == event::ended);
    CHECK(now.line.give_up() == &it);
    return !it.failure && !it.nothing_done && !it.again;
  };
  CHECK(unsure(true, shut));
  CHECK(unsure(true, m::error_message("XX000", "could not write", {}, "PANIC")));
  CHECK(unsure(true, m::error_message("08P01", "the pooler lost it", {}, "FATAL")));
  CHECK(unsure(false, m::error_message("XX000", "could not write", {}, "PANIC")));
  CHECK(unsure(false, m::error_message("08P01", "the pooler lost it", {}, "FATAL")));
  CHECK(unsure(false, m::error_message("26000", "a dead name", {}, "FATAL")));
  CHECK(!unsure(false, shut));
  {
    // A row that did not fit is no word on whether the statement was kept.
    shop now;
    asked<product> wrong(add, number(3));
    sent(now.line, wrong);
    CHECK(hear_all<product>(now.line, prepared_and_bound + message('C', "INSERT 0 1\0"sv) + shut) ==
          event::ended);
    CHECK(!wrong.failure);
    CHECK(now.line.give_up() == &wrong);
  }
  {
    // The server's refusal stands, though the connection ends right behind it.
    shop now;
    asked<void> refused(add, number(1));
    sent(now.line, refused);
    CHECK(hear_all<void>(now.line, m::error_message("23505", "it is there") + shut) ==
          event::ended);
    CHECK(refused.failure == error::already_exists);
    CHECK(now.line.give_up() == &refused);
  }
}

TEST_CASE("postgres: what may commit as it goes is told as nobody knows, outside a transaction") {
  using m = server_side;
  const auto ended_with = [](const std::string& last, bool in_transaction, bool begun) {
    shop now;
    asked<void> it(add, number(3));
    it.said.effect = vtr::postgres::statement_effect::may_commit;
    if (in_transaction)
      it.begins = "begin";
    sent(now.line, it);
    std::string bytes = in_transaction
                            ? message('1', "") + message('2', "") + message('C', "BEGIN\0"sv)
                            : std::string();
    bytes += begun ? prepared_and_bound
                   : message('1', "") + message('t', whole_number(0, 2)) + message('n', "");
    (void)hear_all<void>(now.line, bytes + last);
    (void)now.line.give_up();
    return std::pair(it.failure, it.nothing_done);
  };
  const std::string refused = m::error_message("P0001", "no") + message('Z', "I");
  const std::string shut = m::error_message("57P01", "shutting down", {}, "FATAL");
  const std::pair nobody_knows(std::optional(error::maybe_done), false);
  CHECK(ended_with(refused, false, true) == nobody_knows);
  CHECK(ended_with(shut, false, true) == std::pair(std::optional<error>(), false));
  // It had not begun, or it cannot commit there.
  CHECK(ended_with(refused, false, false) == std::pair(std::optional(error::refused), true));
  CHECK(ended_with(refused, true, true) == std::pair(std::optional(error::refused), true));
}

TEST_CASE("postgres: a sign of life is asked for without a statement, between others") {
  shop here;
  asked<void> first(add, number(2)), last(add, number(3)), alive(""sv, std::tuple());
  alive.only_sync = true;
  const std::string before = sent(here.line, first);
  CHECK_EQ(sent(here.line, alive), std::string("S\0\0\0\4", 5));
  const std::string behind = sent(here.line, last);
  CHECK(!hear_all<void>(here.line, prepared_and_bound + message('C', "INSERT 0 1\0"sv) +
                                       message('Z', "I") + message('Z', "I")));
  CHECK_EQ(first.touched, 1u);
  CHECK(alive.over && !alive.failure);
  CHECK(here.line.give_up() == &last);
  CHECK(here.line.give_up() == nullptr);
}

TEST_CASE("postgres: a code of the server's end, raised as an error, ends a statement alone") {
  shop here;
  asked<void> one(add, number(2)), behind(add, number(3));
  std::string bytes = sent(here.line, one);
  bytes = sent(here.line, behind);
  CHECK(!hear_all<void>(here.line, server_side::error_message("57P01", "raised by a function") +
                                       message('Z', "I") + message('2', "") +
                                       message('C', "INSERT 0 1\0"sv) + message('Z', "I")));
  CHECK(one.failure.has_value());
  CHECK(one.nothing_done);
  CHECK(!behind.failure);
  CHECK_EQ(behind.touched, 1u);
}

TEST_CASE("postgres: what a server may say at any time disturbs nothing") {
  shop here;
  asked<product> one(below, number(2));
  std::string bytes = here.server.take(sent(here.line, one));
  const std::string between = server_side::error_message("01000", "a warning", {}, "WARNING", 'N') +
                              server_side::message('S', "TimeZone\0UTC\0"sv) +
                              server_side::message('A', "\0\0\0\1a\0b\0"sv);
  std::string mixed;
  for (std::string_view left = bytes; !left.empty();) {
    const std::size_t size = postgres::read_head(std::as_bytes(std::span(left)))->size;
    mixed += between;
    mixed += left.substr(0, size);
    left.remove_prefix(size);
  }
  int notices = 0;
  hear(here.line, mixed, [&](session::taken got, std::string_view body) {
    notices += got.what == event::notice ? 1 : 0;
    if (got.what == event::row)
      one.bodies.emplace_back(body);
  });
  CHECK_EQ(one.as_rows().size(), 2u);
  CHECK(notices > 5);
}

TEST_CASE("postgres: a message at the wrong time breaks the connection") {
  using m = server_side;
  const std::string parsed = m::message('1', "");
  const std::string described = parsed + m::message('t', whole_number(0, 2));
  const std::string no_columns = described + m::message('n', "");
  const std::string bound = no_columns + m::message('2', "");
  const std::string done = bound + m::message('C', "INSERT 0 1\0"sv);
  const auto breaks = [](const std::string& bytes) {
    shop here;
    asked<void> one(add, number(2));
    sent(here.line, one);
    const bool broken = hear_all<void>(here.line, bytes) == event::broken;
    here.line.give_up();
    return broken;
  };
  struct moment {
    std::string so_far;
    std::string_view good; // the kinds that may come next
  };
  for (const moment& now : {moment{"", "1"}, moment{parsed, "t"}, moment{described, "n"},
                            moment{no_columns, "2"}, moment{bound, "DC"}, moment{done, "Z"}})
    for (const std::string& following :
         {m::message('1', ""), m::message('2', ""), m::message('3', ""), m::message('t', "\0\0"sv),
          m::message('n', ""), m::message('D', "\0\0"sv), m::message('C', "SELECT 0\0"sv),
          m::message('Z', "I")})
      CHECK_EQ(breaks(now.so_far + following), !now.good.contains(following[0]));
  CHECK(breaks(done + m::message('Z', "X")));
  CHECK(breaks(done + m::message('Z', "")));
  CHECK(breaks(bound + m::message('C', "no end")));
  CHECK(breaks(m::message('E', "no end")));
  CHECK(breaks(m::message('N', "no end")));
  for (const char copy : {'G', 'H', 'W', 'c', 'd', 'V', 'R', 'K', '?'})
    CHECK(breaks(bound + m::message(copy, "")));
  session idle(1);
  CHECK(hear_all<void>(idle, m::message('Z', "I")) == event::broken);
}

// Random statements in random order, with the server forgetting its plans now and then: each
// ends as the plain rule for its number says, whatever is on its way beside it.
TEST_CASE("postgres: whatever goes on beside it, a statement gets its own answer") {
  std::uint64_t retried = 0, refused_ones = 0;
  for (std::uint32_t seed = 0; seed < 300; ++seed) {
    std::mt19937 dice(seed);
    shop here;
    std::vector<std::unique_ptr<asked<product>>> waiting;
    std::vector<std::pair<asked<product>*, std::int64_t>> asked_for;
    std::vector<std::tuple<std::int64_t>> given;
    given.reserve(64);
    const auto send_one = [&](int kind, std::int64_t of, std::string& bytes) {
      given.emplace_back(of);
      waiting.push_back(std::make_unique<asked<product>>(kind == 0   ? by_id
                                                         : kind == 1 ? below
                                                                     : "select wrong"sv,
                                                         given.back()));
      asked_for.emplace_back(waiting.back().get(), kind * 100 + of);
      bytes += sent(here.line, *waiting.back());
    };
    // What is sent, what the server has said and what is heard of it go on independently, so a
    // plan is lost and made anew while statements that use its old name are on their way.
    std::string bytes, coming;
    const auto hear_messages = [&](std::uint_fast32_t count) {
      std::size_t size = 0;
      for (; count != 0 && size < coming.size(); --count)
        size += postgres::read_head(std::as_bytes(std::span(coming).subspan(size)))->size;
      CHECK(!hear_all<product>(here.line, std::string_view(coming).substr(0, size)));
      coming.erase(0, size);
    };
    for (int i = 0; i < 30; ++i) {
      send_one(static_cast<int>(dice() % 3), static_cast<std::int64_t>(dice() % 20), bytes);
      if (dice() % 3 == 0) {
        coming += here.server.take(std::exchange(bytes, {}));
        if (dice() % 3 == 0)
          here.server.forget_statements();
      }
      if (dice() % 2 == 0)
        hear_messages(dice() % 12);
      while (!coming.empty() && dice() % 8 == 0)
        hear_messages(100);
    }
    coming += here.server.take(bytes);
    while (!coming.empty())
      hear_messages(100);
    CHECK_EQ(here.line.under_way(), 0u);
    for (const auto& [one, what] : asked_for) {
      CHECK(one->over);
      const std::int64_t of = what % 100;
      if (one->again) {
        ++retried;
        CHECK(one->bodies.empty());
      } else if (what >= 200) {
        ++refused_ones;
        CHECK(one->failure == error::wrong_statement);
      } else {
        CHECK(!one->failure);
        const auto rows = one->as_rows();
        CHECK_EQ(rows.size(), what >= 100 ? static_cast<std::size_t>(of) : of < 10 ? 1u : 0u);
        for (std::size_t at = 0; at < rows.size(); ++at)
          CHECK_EQ(rows[at].id, what >= 100 ? static_cast<std::int64_t>(at) : of);
      }
    }
  }
  CHECK(retried > 100);
  CHECK(refused_ones > 100);
}

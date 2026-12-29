// What the compiler reads of a statement (statement.hpp).
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/postgres/statement.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using postgres::runs_in;

namespace {
constexpr std::optional<std::size_t> values_in(std::string_view text,
                                               runs_in where = runs_in::shared_connection) {
  const auto found = postgres::detail::check_statement(text, where);
  return found.wrong == nullptr ? std::optional(found.values) : std::nullopt;
}
constexpr bool refused(std::string_view text, runs_in where = runs_in::shared_connection) {
  return !values_in(text, where);
}

// As a call of the library takes them.
template <class... Values>
postgres::statement_text said(postgres::statement<runs_in::shared_connection, Values...> what,
                              const Values&...) {
  return what.said();
}
} // namespace

TEST_CASE("postgres: the places of a statement are counted, not those in texts and comments") {
  CHECK(values_in("select 1") == 0);
  CHECK(values_in("select a from b where c = $1 and d = $2::int") == 2);
  CHECK(values_in("select $2, $1, $2") == 2);
  CHECK(values_in("select '$1', \"$2\", $1") == 1);
  CHECK(values_in("select 'it''s $2', $1") == 1);
  CHECK(values_in("select 'a\\', $1") == 1);
  CHECK(values_in("select E'a\\'$2', $1") == 1);
  CHECK(values_in("select e'\\\\', $1") == 1);
  CHECK(values_in("select $1 -- and $2\n, $2") == 2);
  CHECK(values_in("select /* $3 /* $4 */ $5 */ $1") == 1);
  CHECK(values_in("select $$ $2 ' $$, $1") == 1);
  CHECK(values_in("select $a$ $b$ $$ $2 $a$, $1") == 1);
  CHECK(values_in("select a$1 from b") == 0); // a name may hold a '$'
  CHECK(values_in("(select $1) union (select $2)") == 2);
  CHECK(values_in("select 1; -- the end") == 0);
  CHECK(values_in("select $1 -- and $2\r, $2") == 2);
  // A text goes on on a later line, with the backslashes of its beginning.
  CHECK(values_in("select E'a'\n  'b\\'$2', $1") == 1);
  CHECK(values_in("select E'a' -- more\n 'b\\'$2', $1") == 1);
  CHECK(values_in("select 'a'\n  'b\\', $1") == 1);
  CHECK(values_in("select E'a', 'b\\', $1") == 1);
}

TEST_CASE("postgres: a statement with a hole, without an end or with another behind it is none") {
  CHECK(refused("select $2"));
  CHECK(refused("select $1, $3"));
  CHECK(refused("select $0"));
  CHECK(refused("select $65536"));
  CHECK(refused("select 'open"));
  CHECK(refused("select \"open"));
  CHECK(refused("select E'open\\'"));
  CHECK(refused("select /* open /* */"));
  CHECK(refused("select $a$ open $$"));
  CHECK(refused("select 1; drop table orders"));
  CHECK(refused(""));
  CHECK(refused(" -- nothing\n"));
  CHECK(refused("'text'"));
  CHECK(refused(std::string_view("select 1\0", 9)));
}

TEST_CASE("postgres: what would change a shared connection is refused where it would run") {
  for (const char* const text : {"begin",
                                 "START transaction",
                                 "commit",
                                 "end",
                                 "rollback",
                                 "abort",
                                 "savepoint a",
                                 "set search_path to b",
                                 "set local a to 1",
                                 "reset all",
                                 "discard all",
                                 "listen a",
                                 "unlisten a",
                                 "copy a from stdin",
                                 "create temp table a()",
                                 "CREATE TEMPORARY TABLE a()",
                                 "prepare a as select 1",
                                 "/* first */ begin",
                                 "lock table a",
                                 "--\rbegin\nwork"})
    CHECK(refused(text));
  // What leaves something on the connection without saying so in its first word.
  for (const char* const text :
       {"create local temp table a()", "create GLOBAL temporary table a()",
        "create or replace temp view a as select 1", "create temp sequence a",
        "select b into temp a from c", "select b into local temporary table a from c",
        "with d as (select 1) select * into temporary a from d", "create table pg_temp.a()",
        "create table \"pg_temp\" . a()", "select set_config('role', 'b', false)",
        "select set_config('role', 'b', $1)", "select pg_catalog.set_config('a', f(true), c)",
        "select set_config('role', 'b', not true)", "select set_config('role', 'b', c = true)",
        "declare a cursor with hold for select 1"}) {
    CHECK(refused(text));
    CHECK(refused(text, runs_in::transaction));
  }
  for (const char* const text :
       {"create table temp()", "update a set b = 1", "insert into temp values (1)",
        "insert into temporary (a) values (1)",
        "merge into temp using b on c when matched then "
        "delete",
        "select temp from weather", "select b into kept from c", "create index on temp (a)",
        "select 'pg_temp.a'", "select a from holds with_hold",
        "with hold as (select 1) select * from hold",
        "select set_config('role', f('b', (1)), true)"})
    CHECK(!refused(text));

  const auto here = runs_in::transaction;
  for (const char* const text :
       {"begin", "commit", "rollback", "end", "abort", "set a to 1", "copy a from stdin",
        "prepare transaction 'a'", "create temp table a()"})
    CHECK(refused(text, here));
  CHECK(refused("rollback transaction", here));
  CHECK(refused("rollback work and chain", here));
  CHECK(refused("rollback to a"));
  for (const char* const text : {"savepoint a", "rollback to a", "release a", "set local a to 1",
                                 "rollback transaction to savepoint a", "ROLLBACK WORK TO a",
                                 "SET TRANSACTION isolation level serializable",
                                 "set constraints all deferred", "lock table a"})
    CHECK(!refused(text, here));
}

TEST_CASE("postgres: a statement only reads when nothing in it could write") {
  using postgres::statement_effect;
  const auto effect_of = [](std::string_view text) {
    return postgres::detail::check_statement(text, runs_in::shared_connection).effect;
  };
  for (const char* const text :
       {"select a from b where c = $1", "SELECT count(*), Max(a) FROM b", "values (1), (2)",
        "table b", "show work_mem", "(select 1) union (select 2)",
        "select a from b where c in (1, 2) and (d or not (e))",
        "select coalesce(a, 'f(x)') from b where exists (select 1 from c)",
        "select a::numeric(10, 2) from b -- f(x)", "select a, (b + 1) from c for update"})
    CHECK(effect_of(text) == statement_effect::reads);
  for (const char* const text :
       {"select f(1)", "select a.count(1)", "select \"count\"(1)", "select nextval('a')",
        "select a from b where g ($1)", "select a into b from c", "insert into a values (1)",
        "update a set b = 1", "with a as (select 1) select * from a",
        "explain analyze delete from a", "create index a on b (c)"})
    CHECK(effect_of(text) == statement_effect::changes);
  for (const char* const text : {"call a()", "DO $$ begin commit; end $$", "vacuum a",
                                 "create index concurrently a on b (c)"})
    CHECK(effect_of(text) == statement_effect::may_commit);
  CHECK(said("select a from b").effect == statement_effect::reads);
  CHECK(said(postgres::made_at_run_time("call a()")).effect == statement_effect::may_commit);
}

TEST_CASE("postgres: a literal becomes a statement for the values behind it, a token aside") {
  const auto one = said("select a from b where c = $1", 5);
  CHECK_EQ(one.values, 1);
  CHECK(one.wrong == nullptr);
  CHECK(one.hash != 0);
  CHECK(one.hash != said("select a from b where d = $1", 5).hash);
  CHECK(one.hash == postgres::detail::hash_of("select a from b where c = $1"));
  io::cancel_source stop;
  CHECK_EQ(said("select 1", stop.token()).values, 0);
}

TEST_CASE("postgres: a text made at run time is read when it is used, and says what is wrong") {
  const std::string table = "orders";
  const std::string text = "select id from " + table + " where id = $1";
  const auto good = said(postgres::made_at_run_time(text), 5);
  CHECK(good.wrong == nullptr);
  CHECK_EQ(good.hash, 0u);
  CHECK(said(postgres::made_at_run_time(text)).wrong != nullptr);
  CHECK(said(postgres::made_at_run_time("begin")).wrong != nullptr);
}

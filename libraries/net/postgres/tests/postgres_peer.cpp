// What this library does with a real PostgreSQL server; postgres_peer_test.py starts one and runs
// this program:
//
//   postgres_peer ADDRESS PASSWORD values     every type there and back, and the errors by name
//   postgres_peer ADDRESS PASSWORD late       a request to give a statement up that comes late
//   postgres_peer ADDRESS PASSWORD load       many callers, while the script kills connections and
//                                             the server
//
// `load` writes a line for each thing that a caller put into the table `things`: "kept 12",
// "not_kept 13" or "unknown 14", as the caller was told. The script compares them with the table.
//
// The two go by each other's words, never by their clocks: on a busy machine either may stand still
// for seconds. The script writes a line for what it did or asks (order::next), and the program one
// on its standard error for what it saw.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <poll.h>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/timescale.hpp>

namespace {

using namespace vtr;
using postgres::error;

int wrong = 0;
void expect(bool good, std::string_view what) {
  if (good)
    return;
  ++wrong;
  std::println(stderr, "wrong: {}", what);
}

template <class T>
task<std::optional<error>> error_of(task<T> call) {
  try {
    (void)co_await std::move(call);
  } catch (const failure& thrown) {
    for (int code = 0; code <= static_cast<int>(error::kept_unread); ++code)
      if (thrown.is(static_cast<error>(code)))
        co_return static_cast<error>(code);
    std::println(stderr, "another failure: {}", thrown.what());
    throw;
  }
  co_return std::nullopt;
}

// The script's lines on the standard input. Looked at every 10 ms: the ring has no reads of a pipe.
class orders {
public:
  explicit orders(net::system_network& net) noexcept : net_(net) {}

  // The next line; "" when the script has gone.
  task<std::string> next() {
    for (;;) {
      if (const std::size_t end = read_.find('\n'); end != std::string::npos) {
        std::string line = read_.substr(0, end);
        read_.erase(0, end + 1);
        co_return line;
      }
      pollfd input{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
      if (::poll(&input, 1, 0) > 0) {
        std::array<char, 64> some;
        const ssize_t got = ::read(STDIN_FILENO, some.data(), some.size());
        if (got <= 0)
          co_return "";
        read_.append(some.data(), static_cast<std::size_t>(got));
      } else {
        (void)co_await net_.loop().sleep_for(10_ms);
      }
    }
  }

private:
  net::system_network& net_;
  std::string read_;
};

// --- values -----------------------------------------------------------------------------------

struct everything {
  bool yes;
  std::int16_t small;
  std::int32_t medium;
  std::int64_t large;
  float single;
  double twice;
  std::string_view words;
  std::span<const std::byte> bytes;
  timebase::utc_time moment;
  std::optional<std::int32_t> nothing;
};

task<void> values(postgres::database& shop) {
  const std::array bytes{std::byte{0}, std::byte{255}, std::byte{39}};
  const timebase::utc_time moment{.posix = 1'800'000'000, .fraction = std::uint64_t{1} << 63};
  const auto back = co_await shop.one<everything>(
      "select $1::boolean as yes, $2::smallint as small, $3::integer as medium, "
      "$4::bigint as large, $5::real as single, $6::double precision as twice, "
      "$7::text as words, $8::bytea as bytes, $9::timestamptz as moment, "
      "$10::integer as nothing",
      true, std::int16_t{-7}, std::int32_t{-70'000}, std::int64_t{-7'000'000'000}, 0.5F, 0.1,
      std::string_view("it's \xc3\xa4 $1; --"), std::span<const std::byte>(bytes), moment,
      std::optional<std::int32_t>{});
  expect(back.has_value(), "a row of every type comes back");
  if (back) {
    expect(back->yes && back->small == -7 && back->medium == -70'000, "small numbers");
    expect(back->large == -7'000'000'000 && back->single == 0.5F && back->twice == 0.1, "numbers");
    expect(back->words == "it's \xc3\xa4 $1; --", "a text");
    expect(back->bytes.size() == 3 && back->bytes[0] == bytes[0] && back->bytes[1] == bytes[1],
           "bytes");
    expect(back->moment == moment, "a time");
    expect(!back->nothing, "NULL");
  }
  const std::array<std::int64_t, 3> ids{3, 1, 2};
  const auto sum = co_await shop.one<std::int64_t>(
      "select sum(n)::bigint from unnest($1::bigint[]) as n", std::span<const std::int64_t>(ids));
  expect(sum && *sum == 6, "an array");
  // More rows than one read holds.
  const auto many = co_await shop.all<std::int64_t>(
      "select n from generate_series(1, $1::bigint) as n", std::int64_t{200'000});
  std::int64_t total = 0;
  for (const auto each : many)
    total += each;
  expect(many.size() == 200'000 && total == 20'000'100'000, "200,000 rows");

  // The same without rows of their own: a failure by its name, and the next statement works.
  expect(co_await error_of(shop.execute("insert into things (id, one) values (1, 1), (2, 1)")) ==
             error::already_exists,
         "already_exists");
  expect(co_await error_of(shop.one<std::int64_t>("select id from nowhere")) ==
             error::wrong_statement,
         "wrong_statement");
  expect(co_await error_of(shop.one<std::int32_t>("select id from things")) == error::unlike_struct,
         "unlike_struct");
  expect(co_await error_of(shop.execute("insert into things (id) values (null)")) ==
             error::not_null,
         "not_null");

  // A table that changes under a prepared statement.
  static constexpr char all_of_it[] = "select * from changing";
  expect(co_await error_of(shop.one<std::int64_t>(all_of_it)) == std::nullopt, "before a change");
  (void)co_await shop.execute("alter table changing add column more integer");
  expect(co_await error_of(shop.one<std::int64_t>(all_of_it)) != std::nullopt, "one column more");
  (void)co_await shop.execute("alter table changing drop column more");
  expect(co_await error_of(shop.one<std::int64_t>(all_of_it)) == std::nullopt, "after a change");

  // A transaction that is kept, one that is undone, one in which something failed.
  static constexpr char put[] = "insert into things (id) values ($1)";
  static constexpr char count[] = "select count(*) from things where id between 10 and 19";
  auto kept = co_await shop.begin();
  co_await vtr::when_all(kept.execute(put, std::int64_t{10}), kept.commit());
  auto undone = co_await shop.begin();
  (void)co_await undone.execute(put, std::int64_t{11});
  co_await undone.rollback();
  auto failed = co_await shop.begin(postgres::isolation::serializable);
  (void)co_await failed.execute(put, std::int64_t{12});
  expect(co_await error_of(failed.execute("insert into things (id) values (null)")) ==
             error::not_null,
         "a failure in a transaction");
  expect(co_await error_of(failed.commit()) == error::transaction_failed, "transaction_failed");
  {
    auto dropped = co_await shop.begin();
    (void)co_await dropped.execute(put, std::int64_t{13});
  }
  const auto found = co_await shop.one<std::int64_t>(count);
  expect(found && *found == 1, "one of four transactions is kept");
}

// What the server has done, though the call failed.
task<void> done_all_the_same(postgres::database& shop) {
  static constexpr char count[] = "select count(*) from things where id = $1";
  (void)co_await shop.execute(
      "create function put_and_end(id bigint) returns bigint language plpgsql as $$ begin "
      "insert into things (id) values (id); return id; end $$");
  (void)co_await shop.execute(
      "create procedure put_and_fail(id bigint) language plpgsql as $$ begin "
      "insert into things (id) values (id); commit; raise exception 'late'; end $$");
  // A procedure that commits and then fails has done a part.
  expect(co_await error_of(shop.execute("call put_and_fail($1)", std::int64_t{20})) ==
             error::maybe_done,
         "a procedure that fails outside of a transaction");
  const auto part = co_await shop.one<std::int64_t>(count, std::int64_t{20});
  expect(part && *part == 1, "and it did a part");
  // A function that writes, behind a `select`, whose rows the program cannot take.
  expect(co_await error_of(shop.one<std::int32_t>("select put_and_end($1)", std::int64_t{21})) ==
             error::kept_unread,
         "a select that writes");
  const auto written = co_await shop.one<std::int64_t>(count, std::int64_t{21});
  expect(written && *written == 1, "and it is there");
  // In a transaction the procedure cannot commit, and nothing is kept.
  auto both = co_await shop.begin();
  expect(co_await error_of(both.execute("call put_and_fail($1)", std::int64_t{22})) != std::nullopt,
         "a procedure that commits inside of a transaction");
  co_await both.rollback();
  const auto nothing = co_await shop.one<std::int64_t>(count, std::int64_t{22});
  expect(nothing && *nothing == 0, "nothing of it is there");
}

// rollback() does not wait for a statement that nobody wants.
task<void> undoes(net::system_network& net, postgres::database& shop) {
  const auto begin = net.loop().now();
  auto buy = co_await shop.begin();
  io::cancel_source stop;
  const auto stops = [](net::system_network& on, io::cancel_source& out) -> task<void> {
    (void)co_await on.loop().sleep_for(100_ms);
    out.request_cancel();
  };
  const auto sleeps = [](postgres::transaction& in, io::cancel_token token) -> task<void> {
    const auto slept = co_await in.execute("select pg_sleep(61)", token);
    expect(!slept, "a stopped statement gives nothing");
  };
  co_await vtr::when_all(sleeps(buy, stop.token()), stops(net, stop));
  co_await buy.rollback();
  expect(net.loop().now() - begin < 8_s, "rollback() gives up what is in front of it"); // not 10
  const auto again = co_await shop.one<std::int64_t>("select 5::bigint");
  expect(again && *again == 5, "and the database goes on");
}

// A statement that nobody waits for any more is given up by the server, too.
task<void> gives_up(net::system_network& net, postgres::database& shop) {
  io::cancel_source stop;
  const auto stops = [](net::system_network& on, io::cancel_source& out) -> task<void> {
    (void)co_await on.loop().sleep_for(100_ms);
    out.request_cancel();
  };
  const auto sleeps = [](postgres::database& in, io::cancel_token token) -> task<void> {
    const auto slept = co_await in.execute("select pg_sleep(60)", token);
    expect(!slept, "a stopped statement gives nothing");
  };
  co_await vtr::when_all(sleeps(shop, stop.token()), stops(net, stop));
  bool given_up = false;
  for (const auto begin = net.loop().now(); !given_up && net.loop().now() - begin < 30_s;) {
    const auto sleepers = co_await shop.one<std::int64_t>(
        "select count(*) from pg_stat_activity where state = 'active' and query like "
        "'%pg_sleep(60)%' and pid <> pg_backend_pid()");
    given_up = sleepers && *sleepers == 0;
    if (!given_up)
      (void)co_await net.loop().sleep_for(50_ms);
  }
  expect(given_up, "the server has given it up");
}

// The server is so busy that it hears a request to give a statement up only when that is long over.
// It must not hit the next one.
task<void> late_request(net::system_network& net, std::string_view address,
                        std::string_view password) {
  postgres::database shop(
      net, {.address = address, .password = password, .connections = 1, .within = 30_s});
  (void)co_await shop.one<std::int64_t>("select 1::bigint");
  orders script(net);
  std::println(stderr, "started"); // the script stops the server's first process now
  expect(co_await script.next() == "stopped", "the script has stopped it");
  io::cancel_source stop;
  const auto stops = [](net::system_network& on, io::cancel_source& out) -> task<void> {
    (void)co_await on.loop().sleep_for(200_ms);
    out.request_cancel();
  };
  const auto sleeps = [](postgres::database& in, io::cancel_token token) -> task<void> {
    const auto slept = co_await in.execute("select pg_sleep(3)", token);
    expect(!slept, "a stopped statement gives nothing");
  };
  co_await vtr::when_all(sleeps(shop, stop.token()), stops(net, stop));
  // The statement is over, and the pool has waited long enough for the request's end
  // (detail::cancel_within).
  (void)co_await net.loop().sleep_for(6500_ms);
  const auto puts = [](postgres::database& in) -> task<void> {
    const auto put = co_await in.execute("insert into things (id) select 30 from pg_sleep(2)");
    expect(put == 1, "a later statement is not given up");
  };
  const auto tells = [](net::system_network& on) -> task<void> {
    (void)co_await on.loop().sleep_for(300_ms);
    std::println(stderr, "going on"); // the script lets that process hear the request now
  };
  co_await vtr::when_all(puts(shop), tells(net));
  expect(shop.stats().opened == 2, "it has another connection");
}

// --- load -------------------------------------------------------------------------------------

constexpr unsigned callers = 60;

struct load_state {
  net::system_network& net;
  postgres::database& shop;
  bool goes_on = true;
  std::int64_t next = 0;
  int kept = 0, not_kept = 0, unknown = 0, read = 0;
  // For each caller, when the last of its turns began that was served, and the last that was not.
  std::array<time::instant, callers> served, failed;
};

constexpr char put_slowly[] =
    "insert into things (id) select $1::bigint from pg_sleep(0.002)"; // so that some are cut

bool may_be_kept(const failure& thrown) {
  return thrown.is(error::maybe_done) || thrown.is(error::kept_unread);
}
void tell(load_state& state, std::int64_t id, std::optional<bool> kept) {
  ++(!kept ? state.unknown : *kept ? state.kept : state.not_kept);
  std::println("{} {}", !kept ? "unknown" : *kept ? "kept" : "not_kept", id);
}

// A turn of a caller: whether it got what it asked for.
task<bool> put_alone(load_state& state) {
  const std::int64_t id = ++state.next;
  std::optional<bool> kept;
  try {
    kept = co_await state.shop.execute(put_slowly, id) == 1;
  } catch (const failure& thrown) {
    if (!may_be_kept(thrown))
      kept = false;
  }
  tell(state, id, kept);
  co_return kept.value_or(false);
}

task<bool> put_two(load_state& state, bool at_once) {
  const std::int64_t first = ++state.next, second = ++state.next;
  std::optional<bool> kept;
  try {
    auto both = co_await state.shop.begin();
    (void)co_await both.execute(put_slowly, first);
    if (at_once) {
      co_await vtr::when_all(both.execute(put_slowly, second), both.commit());
    } else {
      (void)co_await both.execute(put_slowly, second);
      co_await both.commit();
    }
    kept = true;
  } catch (const failure& thrown) {
    if (!may_be_kept(thrown))
      kept = false;
  }
  tell(state, first, kept);
  tell(state, second, kept);
  co_return kept.value_or(false);
}

task<bool> read_one(load_state& state) {
  try {
    const std::int64_t id = ++state.next; // never put there
    const auto same = co_await state.shop.one<std::int64_t>("select $1::bigint", id);
    expect(same && *same == id, "a read gets its own row");
    ++state.read;
  } catch (const failure&) { // it was cut, and that is all there is to know
    co_return false;
  }
  co_return true;
}

task<void> caller(load_state& state, unsigned number) {
  for (unsigned turn = number; state.goes_on; ++turn) {
    const auto begin = state.net.loop().now();
    bool good = false;
    if (turn % 4 == 0)
      good = co_await put_alone(state);
    else if (turn % 4 == 1)
      good = co_await read_one(state);
    else
      good = co_await put_two(state, turn % 4 == 2);
    (good ? state.served : state.failed)[number] = begin;
    if (!good) // while the server is away nobody hammers at it
      (void)co_await state.net.loop().sleep_for(50_ms);
  }
}

// Answers the script's lines until it says "done". Both questions are about turns that began after
// the question was read, so what the script did before it asked has been done.
//   served   until each caller has been served: "served after 0.021 s, unknown 3"
//   away     until each caller has been told that it was not, and none was: "away after 0.052 s"
task<void> answers(load_state& state) {
  // Nobody waits longer. A call ends within 10 s (`within`), and may have to be made again.
  constexpr auto longest = 30_s;
  orders script(state.net);
  for (;;) {
    const std::string asked = co_await script.next();
    if (asked != "served" && asked != "away")
      break;
    const auto begin = state.net.loop().now();
    const auto since = [&](const time::instant& turn) { return turn >= begin; };
    const auto& wanted = asked == "served" ? state.served : state.failed;
    while (!std::ranges::all_of(wanted, since) && state.net.loop().now() - begin < longest)
      (void)co_await state.net.loop().sleep_for(5_ms);
    const auto without = callers - std::ranges::count_if(wanted, since);
    if (without != 0)
      std::println(stderr, "{} of {} callers were not {} in {} s", without, callers, asked,
                   longest.ns / (1_s).ns);
    else if (asked == "away" && std::ranges::any_of(state.served, since))
      std::println(stderr, "a caller was served");
    else
      std::println(stderr, "{} after {:.3f} s, unknown {}", asked,
                   static_cast<double>((state.net.loop().now() - begin).ns) / 1e9, state.unknown);
  }
  state.goes_on = false;
}

task<void> load(net::system_network& net, postgres::database& shop) {
  load_state state{.net = net, .shop = shop, .served = {}, .failed = {}};
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (unsigned number = 0; number < callers; ++number)
      scope.start(caller(state, number));
    scope.start(answers(state));
  });
  const auto stats = shop.stats();
  expect(stats.lent == 0, "nothing is lent any more");
  std::println(stderr,
               "kept {}, not kept {}, unknown {}, read {}; {} connections, {} opened, {} failed",
               state.kept, state.not_kept, state.unknown, state.read, stats.connections,
               stats.opened, stats.failed);
}

task<int> all_of_it(net::system_network& net, std::span<char*> words) {
  postgres::database shop(
      net, {.address = words[1], .password = words[2], .connections = 8, .within = 10_s});
  if (std::string_view(words[3]) == "load") {
    co_await load(net, shop);
  } else if (std::string_view(words[3]) == "late") {
    co_await late_request(net, words[1], words[2]);
  } else {
    co_await values(shop);
    co_await done_all_the_same(shop);
    co_await undoes(net, shop);
    co_await gives_up(net, shop);
  }
  co_return wrong == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) try {
  if (argc != 4)
    return std::puts("usage: postgres_peer ADDRESS PASSWORD values | late | load"), 1;
  const std::span words(argv, static_cast<std::size_t>(argc));
  return net::run([&](auto& net) { return all_of_it(net, words); });
} catch (const std::exception& thrown) {
  std::println(stderr, "{}", thrown.what());
  return 1;
}

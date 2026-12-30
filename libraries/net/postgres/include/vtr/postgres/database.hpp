// A PostgreSQL database, for a program on any net::network:
//
//   struct product { std::int64_t id; std::string_view name; int price_cents; };
//
//   postgres::database shop(net, {.address = "shop@127.0.0.1/shop", .password = word});
//   const auto found = co_await shop.one<product>(
//       "select id, name, price_cents from products where id = $1", id);
//   if (!found)
//     ... // there is no such row
//
//   auto buy = co_await shop.begin();
//   const auto order = co_await buy.one<std::int64_t>("insert into orders ... returning id", who);
//   co_await vtr::when_all(buy.execute("update stock set ...", id), buy.commit());
//
// Statements. The text is a literal that the compiler reads: $1, $2 and so on are the values
// behind it. One that is made while the program runs is postgres::made_at_run_time(text). A
// literal is prepared once for each connection.
//
// Values are copied into the call, but not the bytes that a std::string_view or a std::span looks
// at: they stay until the call has been awaited.
//
// Rows become a struct by the names of its members, or a single value (`one<std::int64_t>`).
// value.hpp has the types.
//
// An answer holds the memory in which its rows came, 16 KiB or more, until it goes: one row that
// a program keeps for long is better copied (`keep`, or `all` into an arena).
//
// Connections. A statement goes to a connection that has no work, and one is opened when all have
// some, up to the most; from then on many statements are on their way on one connection, each
// answered by itself. One that nobody uses for five minutes is closed. Whatever a statement would
// leave on its connection falls on others, so `set`, `listen` or a temporary table do not compile;
// statement.hpp says what the compiler cannot see.
//
// Time. A call takes 30 s at most (database_config::within), its wait for a connection
// included. With a token as its last argument it can be stopped before, and gives a
// std::optional of what it gives otherwise, empty when it was stopped. The connection goes on
// for the others in both cases.
//
// What fails is thrown: error.hpp has the list. Two of its errors say that the server has done
// something although the call failed, or may have: `maybe_done` and `kept_unread`.
//
// While a transaction has the only connection (.connections = 1, or one for this core), every other
// call waits for its end. A program that asks the database, and not the transaction that it has
// itself, waits for itself then: until its limit, when `all_in_transactions` is thrown. With more
// connections one is never given to a transaction, but such a statement does not see what the
// transaction has changed, and can wait for its locks.
//
// A database belongs to one core. It ends before its network and after all calls to it, or the
// program ends with a line that says so.
//
// A program starts nothing for it. The call that needs another connection opens it, and lets the
// coroutine that reads and writes there go (vtr::start_detached). That one ends when the server
// hangs up or the database goes, without waiting for the server, and net::run waits for it. So a
// database can be a member of what a program keeps for each core, and goes after the tasks that
// ask it.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/postgres/answer.hpp>
#include <vtr/postgres/config.hpp> // IWYU pragma: export
#include <vtr/postgres/detail/calls.hpp>
#include <vtr/postgres/detail/drive.hpp>
#include <vtr/postgres/detail/pool.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/row_type.hpp>
#include <vtr/postgres/statement.hpp>

namespace vtr::postgres {

class database;
class batch;

// How much a transaction sees of others that run beside it. With all but the first the server can
// refuse a statement or the commit (`serialization`): then the whole transaction is run again.
enum class isolation : std::uint8_t { read_committed, repeatable_read, serializable };

// Statements that are kept together or not at all. It has a connection to itself until its end,
// which is commit(), rollback() or its destructor, which undoes it without waiting.
//
// Statements that do not need each other's answers can go out together, the commit too:
// `when_all(buy.execute(...), buy.commit())` takes one round trip. When the server refuses one of
// them, nothing of the transaction is kept, and commit() throws, too. What it finds nothing wrong
// with is kept: rows that do not fit the struct are `kept_unread` then.
//
// A statement that failed, was stopped or came too late ends the transaction: what follows throws
// `transaction_failed`. After its end, or when it was moved from, a use ends the program; but
// rollback() behind a commit() that failed does nothing.
class [[nodiscard("a transaction that nobody holds is undone at once")]] transaction {
public:
  using lives_on_network = void; // net::needs_network

  transaction(transaction&& from) noexcept : pool_(from.pool_), in_(std::move(from.in_)) {}
  transaction& operator=(transaction&& from) noexcept {
    transaction old(std::move(*this));
    pool_ = from.pool_;
    in_ = std::move(from.in_);
    return *this;
  }
  ~transaction() { in_.undo(); }

  // As those of a database.
  template <row_type T, class... Values>
  auto one(statement<runs_in::transaction, Values...> text, Values... values) {
    detail::missing_unless_made guard(in_.on(), in_.number());
    auto out = detail::ask_one<T>(*pool_, in(), text.said(), detail::pack(std::move(values)...));
    guard.made();
    return out;
  }
  template <row_type T, class... Values>
  auto all(statement<runs_in::transaction, Values...> text, Values... values) {
    detail::missing_unless_made guard(in_.on(), in_.number());
    auto out = detail::ask_all<T>(*pool_, in(), text.said(), detail::pack(std::move(values)...));
    guard.made();
    return out;
  }
  template <row_type T, class... Values>
  auto all(alloc::arena& into, statement<runs_in::transaction, Values...> text, Values... values) {
    detail::missing_unless_made guard(in_.on(), in_.number());
    auto out = detail::ask_all_into<T>(*pool_, in(), into, text.said(),
                                       detail::pack(std::move(values)...));
    guard.made();
    return out;
  }
  template <class... Values>
  auto execute(statement<runs_in::transaction, Values...> text, Values... values) {
    detail::missing_unless_made guard(in_.on(), in_.number());
    auto out = detail::ask_count(*pool_, in(), text.said(), detail::pack(std::move(values)...));
    guard.made();
    return out;
  }

  // Keeps all of it. It has to be awaited: a program that forgets that ends with a line that says
  // so, since it would tell its caller of an order that nobody has.
  // Throws: state_conflict (transaction_failed) when a statement had failed, and what the server
  // finds only at the end (missing_reference, serialization, ...); then nothing is kept.
  // connection_failure (connection_lost): nothing is kept; (maybe_done): nobody knows.
  [[nodiscard("nothing is kept until commit() has been awaited")]] task<void> commit() {
    return detail::commit(
        *pool_, in(),
        detail::has_to_be_awaited("postgres: commit() was called and not awaited, so nothing "
                                  "would be kept: write co_await in front of it"));
  }
  // Undoes all of it, and waits until others can have what it had locked; a statement of it that
  // was stopped and still runs is given up. Does not throw but for memory.
  [[nodiscard("co_await it, or let the transaction go")]] task<void> rollback() {
    return detail::undo(*pool_, in());
  }

private:
  friend class database;
  transaction(detail::pool& of, detail::loan in) noexcept : pool_(&of), in_(std::move(in)) {}
  static task<transaction> begin(detail::pool& of, isolation how);
  static task<std::optional<transaction>> begin(detail::pool& of, isolation how,
                                                io::cancel_token stop);
  detail::loan in() const {
    if (!in_)
      panic("postgres: a transaction was used that was moved from");
    return in_.share();
  }

  detail::pool* pool_;
  detail::loan in_;
};

// The database of a program: its connections, and the calls that share them.
class database {
public:
  using lives_on_network = void; // net::needs_network

  // Opens nothing yet: the first call does. Throws: invalid_argument (bad_address, bad_config);
  // out_of_space (no_memory).
  template <net::network Network>
  database(Network& net, const database_config& how)
      : pool_(net.loop(), detail::calls_of(net), how, detail::share_of(net, how.connections)) {}
  database(const database&) = delete;
  database& operator=(const database&) = delete;

  // The one row that a statement gives, or none: a row<T>. More is `too_many_rows`.
  template <row_type T, class... Values>
  auto one(statement<runs_in::shared_connection, Values...> text, Values... values) {
    return detail::ask_one<T>(pool_, {}, text.said(), detail::pack(std::move(values)...));
  }
  // All rows that it gives: a rows<T>.
  template <row_type T, class... Values>
  auto all(statement<runs_in::shared_connection, Values...> text, Values... values) {
    return detail::ask_all<T>(pool_, {}, text.said(), detail::pack(std::move(values)...));
  }
  // The same as plain values in the arena, with their texts: a std::span<const T> that is good
  // for as long as the arena keeps it.
  template <row_type T, class... Values>
  auto all(alloc::arena& into, statement<runs_in::shared_connection, Values...> text,
           Values... values) {
    return detail::ask_all_into<T>(pool_, {}, into, text.said(),
                                   detail::pack(std::move(values)...));
  }
  // How many rows it has inserted, changed or deleted: a std::uint64_t.
  template <class... Values>
  auto execute(statement<runs_in::shared_connection, Values...> text, Values... values) {
    return detail::ask_count(pool_, {}, text.said(), detail::pack(std::move(values)...));
  }

  // A transaction. It waits for a connection of its own, but not for the server: BEGIN goes with
  // its first statement.
  // A database with one connection lends that one. A single statement inside of the transaction
  // then waits for its end, and so for itself, until its time is up.
  task<transaction> begin(isolation how = isolation::read_committed) {
    return transaction::begin(pool_, how);
  }
  // Empty when it was stopped.
  task<std::optional<transaction>> begin(io::cancel_token stop) {
    return transaction::begin(pool_, isolation::read_committed, stop);
  }
  task<std::optional<transaction>> begin(isolation how, io::cancel_token stop) {
    return transaction::begin(pool_, how, stop);
  }

  [[nodiscard]] database_stats stats() const noexcept { return pool_.stats(); }

private:
  friend class batch; // batch.hpp
  detail::pool pool_;
};

inline task<transaction> transaction::begin(detail::pool& of, isolation how) {
  detail::line* const lent = co_await of.borrow(detail::begin_text(how), {});
  co_return transaction(of, detail::loan(*lent)); // there was no token
}
inline task<std::optional<transaction>> transaction::begin(detail::pool& of, isolation how,
                                                           io::cancel_token stop) {
  detail::line* const lent = co_await of.borrow(detail::begin_text(how), stop);
  if (lent == nullptr)
    co_return std::nullopt;
  co_return transaction(of, detail::loan(*lent));
}

} // namespace vtr::postgres

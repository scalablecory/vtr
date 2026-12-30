// Many statements that go to the server in one piece and are answered in one:
//
//   postgres::batch asks(shop, arena);                  // nothing is sent yet
//   for (std::size_t i = 0; i != ids.size(); ++i)
//     found[i] = asks.one<product>("select id, name from products where id = $1", ids[i]);
//   co_await asks.run();                                // one way there and back
//   for (const auto& each : found)
//     if (const std::optional<product>& row = each.get())
//       use(row->name);
//
// where `found` is a list of postgres::answer<std::optional<product>>. So a page that needs 500
// rows by their ids waits for the server once, however many others ask at the same time.
//
// It is no transaction, and promises no order. Each statement ends by itself, and one that the
// server refuses takes no other with it: the rest is done and kept. One whose plan the server has
// lost goes once more, behind all the others: an update and then an insert can run the other way
// round, with both answers good. Statements that belong together, or have to run one after the
// other, go into a transaction (database.hpp), which has a connection to itself: `when_all` of
// its calls is what a batch is here.
//
// What fails. run() waits until all are over, and then throws what the first of them failed with,
// in the order in which they were added. So behind a run() that did not throw every answer is good.
// Whoever wants to know more catches that and asks each answer: get() gives what its statement
// gave, or throws its own failure. The errors are those of a single statement (error.hpp).
//
// What it costs. All of them go to one connection, behind the others that are on it, and what is
// put there afterwards waits for the whole batch; new calls take another connection as long as one
// has room. When the connection breaks, or the time is up, each statement that writes and was not
// answered is `maybe_done`, so a batch of 500 can leave 500 of which nobody knows. And all of it
// lies in memory until it is sent. For what takes the server long, smaller batches are better.
//
// Memory. The statements, copies of their values with texts and lists, and the answers lie in the
// arena, which a web server has for each request. An answer is good for as long as the arena keeps
// it, also when the batch has gone. The arena and the database have to outlive the batch, and the
// task of its run() too. A batch belongs to one task.
//
// A batch may go before its run(): a handler that adds a row for each line of a request's body
// gives up when the client leaves, and nothing of it is sent. Nobody can tell that from a run()
// that was forgotten, or not awaited, so the program goes on either way, and database_stats
// counts these statements as `unsent`. A test of the program's own finds a forgotten one there.
#pragma once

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
#include <vtr/postgres/answer.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/postgres/detail/calls.hpp>
#include <vtr/postgres/detail/line.hpp>
#include <vtr/postgres/detail/pool.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/row_type.hpp>
#include <vtr/postgres/session.hpp>
#include <vtr/postgres/statement.hpp>

namespace vtr::postgres {

namespace detail {

// A statement of a batch, in the batch's arena.
struct batched {
  statement_text said;
  std::span<const wanted_column> wanted;
  bool one_row = false;
  bool over = false; // it has its answer, or its failure
  std::optional<opening_failure> failed;
  request* sent = nullptr; // while it is on its way; the pool's
  batched* next = nullptr;
  values_view (*values)(const batched& one) noexcept = nullptr;
  // Puts what came into the arena. Throws: out_of_space (no_memory).
  void (*take)(batched& one, request& came, alloc::arena& into) = nullptr;
};
inline void fail(batched& one, const opening_failure& why) noexcept {
  one.failed = why;
  one.over = true;
}
// The statements of a batch, or of a run() that nobody has awaited yet. Those that go with it are
// counted, unless an exception takes it along, which says more.
class unsent_ones {
public:
  unsent_ones(pool& of, batched* first) noexcept : of_(&of), first_(first) {}
  unsent_ones(unsent_ones&& from) noexcept
      : of_(from.of_), first_(std::exchange(from.first_, nullptr)) {}
  unsent_ones& operator=(unsent_ones&&) = delete;
  ~unsent_ones() {
    if (std::uncaught_exceptions() == 0)
      for (const batched* each = first_; each != nullptr; each = each->next)
        of_->count_unsent();
  }
  // They are asked now.
  batched* taken() noexcept { return std::exchange(first_, nullptr); }

private:
  pool* of_;
  batched* first_;
};
// When run() has no memory for its own frame, that is the failure of each of its statements.
struct failed_unless_asked {
  explicit failed_unless_asked(batched* those) noexcept : first(those) {}
  failed_unless_asked(const failed_unless_asked&) = delete;
  failed_unless_asked& operator=(const failed_unless_asked&) = delete;
  ~failed_unless_asked() {
    for (batched* each = first; each != nullptr; each = each->next)
      fail(*each, {.code = error::no_memory});
  }
  batched* first; // null when they are asked
};
// With what it gives.
template <class Result>
struct batched_for : batched {
  Result got{};
};
// And with its values.
template <class Result, class... V>
struct batched_call : batched_for<Result> {
  explicit batched_call(const std::tuple<V...>& given) noexcept : with(given) {}
  std::tuple<V...> with;
};

// A value that looks at nothing outside of the arena. Throws: out_of_space (no_memory).
template <class V>
V lasting(alloc::arena& into, const V& value) {
  return kept(into, value);
}
template <class E>
  requires(!std::is_same_v<E, std::byte>)
std::span<const E> lasting(alloc::arena& into, const std::span<const E>& list) {
  if (list.empty())
    return {};
  auto* const all = static_cast<E*>(into.allocate(list.size_bytes(), alignof(E)));
  if (all == nullptr)
    raise_error(error::no_memory);
  std::size_t at = 0;
  for (const E& each : list)
    ::new (all + at++) E(lasting(into, each));
  return {all, at};
}
template <class V>
std::optional<V> lasting(alloc::arena& into, const std::optional<V>& value) {
  return value ? std::optional<V>(lasting(into, *value)) : std::nullopt;
}

} // namespace detail

// What a statement of a batch gives: a std::optional<T> for one(), a std::span<const T> for all()
// and a std::uint64_t for execute().
template <class Result>
class answer {
public:
  // Of no statement: it is there for a list, to be filled.
  answer() noexcept = default;

  // Behind run(). Throws: what the statement failed with. Before run() is over, the program ends
  // with a line that says so.
  [[nodiscard]] const Result& get() const {
    if (of_ == nullptr || !of_->over)
      panic("postgres: an answer of a batch was asked for before its run() was over: "
            "co_await run() first");
    if (of_->failed)
      of_->failed->raise();
    return of_->got;
  }

private:
  friend class batch;
  explicit answer(const detail::batched_for<Result>& of) noexcept : of_(&of) {}
  const detail::batched_for<Result>* of_ = nullptr;
};

// Statements that are sent together (see the top of this file).
class batch {
public:
  using lives_on_network = void; // net::needs_network

  // Both have to outlive it.
  batch(database& of, alloc::arena& into) noexcept : pool_(&of.pool_), arena_(&into) {}
  batch(const batch&) = delete;
  batch& operator=(const batch&) = delete;
  ~batch() { const detail::unsent_ones gone(*pool_, first_); }

  // As those of a database, but that they only add the statement. Each throws: out_of_space
  // (no_memory), when the arena is full.
  template <row_type T, class... Values>
  answer<std::optional<T>> one(statement<runs_in::shared_connection, Values...> text,
                               Values... values) {
    return add<std::optional<T>, detail::wanted_by<T>, true>(
        text.said(), detail::pack(std::move(values)...),
        [](detail::batched& one, detail::request& came, alloc::arena& into) {
          const row<T> found(std::move(came.came), detail::places_in<T>(came));
          if (found)
            static_cast<detail::batched_for<std::optional<T>>&>(one).got.emplace(found.keep(into));
        });
  }
  template <row_type T, class... Values>
  answer<std::span<const T>> all(statement<runs_in::shared_connection, Values...> text,
                                 Values... values) {
    return add<std::span<const T>, detail::wanted_by<T>, false>(
        text.said(), detail::pack(std::move(values)...),
        [](detail::batched& one, detail::request& came, alloc::arena& into) {
          const rows<T> found(std::move(came.came), detail::places_in<T>(came));
          static_cast<detail::batched_for<std::span<const T>>&>(one).got = found.keep(into);
        });
  }
  template <class... Values>
  answer<std::uint64_t> execute(statement<runs_in::shared_connection, Values...> text,
                                Values... values) {
    return add<std::uint64_t, no_columns, false>(
        text.said(), detail::pack(std::move(values)...),
        [](detail::batched& one, detail::request& came, alloc::arena&) {
          static_cast<detail::batched_for<std::uint64_t>&>(one).got = came.touched;
        });
  }

  // Sends what was added since the last run(), and waits for all of its answers; a batch without
  // statements sends nothing. All of it takes the database's `within` at most, and what has not
  // been answered by then is `timed_out` or `maybe_done`.
  // Throws: what the first of them failed with that did, when all are over.
  [[nodiscard("nothing is sent until run() has been awaited")]] task<void> run() {
    detail::failed_unless_asked begins(taken());
    auto out = without_answer(pool_->ask_many({*pool_, begins.first}, *arena_, {}));
    begins.first = nullptr;
    return out;
  }
  // The same until `stop`: then it gives false and throws nothing, and what has not been answered
  // is as when the time is up. The server goes on with what it has, unless that is more than 64
  // for which nobody waits: then the connection is closed after a second.
  [[nodiscard("nothing is sent until run() has been awaited")]] task<bool>
  run(io::cancel_token stop) {
    detail::failed_unless_asked begins(taken());
    auto out = pool_->ask_many({*pool_, begins.first}, *arena_, stop);
    begins.first = nullptr;
    return out;
  }

private:
  static constexpr std::span<const detail::wanted_column> no_columns{};

  // Those that this run() asks.
  detail::batched* taken() noexcept {
    last_ = nullptr;
    return std::exchange(first_, nullptr);
  }
  static task<void> without_answer(task<bool> asks) { (void)co_await std::move(asks); }

  template <class Result, const auto& Wanted, bool OneRow, bool S, class... V>
  answer<Result> add(const statement_text& said, const detail::packed<S, V...>& with,
                     void (*take)(detail::batched&, detail::request&, alloc::arena&)) {
    static_assert(!S, "postgres: a batch is stopped as a whole: the token goes to run()");
    using call = detail::batched_call<Result, V...>;
    call* const made = arena_->make<call>(std::apply(
        [&](const V&... value) { return std::tuple<V...>(detail::lasting(*arena_, value)...); },
        with.values));
    if (made == nullptr)
      raise_error(error::no_memory);
    made->said = said;
    if (said.hash == 0) // a literal stays by itself
      made->said.text = detail::lasting(*arena_, said.text);
    made->wanted = Wanted;
    made->one_row = OneRow;
    made->values = [](const detail::batched& one) noexcept {
      return view_of(static_cast<const call&>(one).with);
    };
    made->take = take;
    (last_ == nullptr ? first_ : last_->next) = made;
    last_ = made;
    return answer<Result>(*made);
  }

  detail::pool* pool_;
  alloc::arena* arena_;
  detail::batched* first_ = nullptr; // those that were not sent yet, in their order
  detail::batched* last_ = nullptr;
};

} // namespace vtr::postgres

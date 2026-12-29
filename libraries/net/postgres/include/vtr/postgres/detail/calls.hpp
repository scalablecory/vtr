// The calls of a database and of a transaction, which are the same but for the connection: what
// they do with a statement's types, before and after the pool.
#pragma once

#include <algorithm>
#include <array>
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
#include <vtr/postgres/answer.hpp>
#include <vtr/postgres/detail/pool.hpp>
#include <vtr/postgres/session.hpp>
#include <vtr/postgres/value.hpp>

namespace vtr::postgres {

enum class isolation : std::uint8_t;

namespace detail {

const char* begin_text(isolation how) noexcept;

// What the program's console is told of a number of connections that is under two for each core,
// in `room`.
std::string_view few_for(std::span<char> room, std::uint32_t all, std::size_t cores) noexcept;
inline constexpr std::size_t few_for_most = 240;

// The connections of the whole program when it configured no number.
constexpr std::uint32_t usual_connections(std::size_t cores) noexcept {
  return static_cast<std::uint32_t>(std::max<std::size_t>(16, 2 * cores));
}

// This core's part of the connections, all of them together never more than what was configured.
// The first core tells the console when a core has only one, or none, which is refused on each of
// them: invalid_argument (fewer_than_cores).
template <class Network>
std::uint32_t share_of(Network&& net, std::optional<std::uint32_t> wanted) {
  if constexpr (requires { net.core().share_of(std::size_t{}); }) {
    const std::size_t cores = net.core().count();
    const std::uint32_t all = wanted.value_or(usual_connections(cores));
    if (all == 0)
      return 0; // which the pool refuses
    if constexpr (requires { net.tell(std::string_view()); }) {
      if (net.core().first() && cores > 1 && all < 2 * cores) {
        std::array<char, few_for_most> room;
        net.tell(few_for(room, all, cores));
      }
    }
    if (all < cores)
      raise_error(error::fewer_than_cores);
    return static_cast<std::uint32_t>(net.core().share_of(all));
  } else {
    return wanted.value_or(usual_connections(1));
  }
}

// A line that is lent to a transaction, and a share of the line itself: so a task that was made
// from the transaction finds it also when that has gone, and can say so.
class loan {
public:
  loan() noexcept = default;
  // Takes over the share that lend() has made.
  explicit loan(line& lent) noexcept : on_(&lent), number_(lent.loan().number) {}
  loan(loan&& from) noexcept : on_(std::exchange(from.on_, nullptr)), number_(from.number_) {}
  loan& operator=(loan&& from) noexcept {
    loan old(std::move(*this));
    on_ = std::exchange(from.on_, nullptr);
    number_ = from.number_;
    return *this;
  }
  ~loan() {
    if (on_ != nullptr)
      on_->let_go();
  }

  explicit operator bool() const noexcept { return on_ != nullptr; }
  [[nodiscard]] line* on() const noexcept { return on_; }
  [[nodiscard]] std::uint32_t number() const noexcept { return number_; }
  [[nodiscard]] loan share() const noexcept {
    on_->hold();
    loan out;
    out.on_ = on_;
    out.number_ = number_;
    return out;
  }
  // Ends the transaction, if nobody has.
  void undo() noexcept {
    if (on_ != nullptr && on_->loan().number == number_)
      on_->roll_back();
  }

private:
  line* on_ = nullptr;
  std::uint32_t number_ = 0;
};

// The values of a call, and its token when it has one.
template <bool Stoppable, class... V>
struct packed {
  static constexpr bool stoppable = Stoppable;
  std::tuple<V...> values;
  io::cancel_token stop;
};

template <class V>
V value_of(V value) noexcept {
  return value;
}
inline std::string_view value_of(const char* text) noexcept { return text; }

template <class... V>
auto pack(V... values) noexcept {
  constexpr std::size_t count = count_of_values<V...>;
  constexpr bool stoppable = count != sizeof...(V);
  std::tuple all(value_of(std::move(values))...);
  return [&]<std::size_t... I>(std::index_sequence<I...>) {
    using given = std::tuple<decltype(value_of(std::declval<V>()))..., io::cancel_token>;
    static_assert((sendable<std::tuple_element_t<I, given>> && ...),
                  "postgres: a value has a type that no column takes: see vtr/postgres/value.hpp. "
                  "An unsigned number is converted to a std::int64_t, a std::string goes as a "
                  "std::string_view that looks at it, and a token is the last argument");
    if constexpr (stoppable) {
      const io::cancel_token stop = std::get<count>(all);
      return packed<true, std::tuple_element_t<I, given>...>{{std::get<I>(std::move(all))...},
                                                             stop};
    } else
      return packed<false, std::tuple_element_t<I, given>...>{{std::get<I>(std::move(all))...}, {}};
  }(std::make_index_sequence<count>{});
}

// What a call gives: with a token it may give nothing.
template <class T, bool Stoppable>
using given = std::conditional_t<Stoppable, std::optional<T>, T>;

template <bool S, class... V>
question question_of(const loan& in, const statement_text& said, const packed<S, V...>& with,
                     std::span<const wanted_column> wanted, bool one_row) noexcept {
  return {.said = said,
          .values = view_of(with.values),
          .wanted = wanted,
          .one_row = one_row,
          .in = in.on(),
          .loan = in.number()};
}
template <class T>
places_of<T> places_in(const exchange& one) noexcept {
  places_of<T> out;
  std::copy_n(one.places().begin(), out.size(), out.begin());
  return out;
}

template <class T, bool S, class... V>
task<given<row<T>, S>> ask_one(pool& from, loan in, statement_text said, packed<S, V...> with) {
  const asked got = co_await from.ask(question_of(in, said, with, wanted_by<T>, true), with.stop);
  if constexpr (S)
    if (!got)
      co_return std::nullopt;
  co_return row<T>(std::move(got->came), places_in<T>(*got.operator->()));
}
template <class T, bool S, class... V>
task<given<rows<T>, S>> ask_all(pool& from, loan in, statement_text said, packed<S, V...> with) {
  const asked got = co_await from.ask(question_of(in, said, with, wanted_by<T>, false), with.stop);
  if constexpr (S)
    if (!got)
      co_return std::nullopt;
  co_return rows<T>(std::move(got->came), places_in<T>(*got.operator->()));
}
template <class T, bool S, class... V>
task<given<std::span<const T>, S>> ask_all_into(pool& from, loan in, alloc::arena& into,
                                                statement_text said, packed<S, V...> with) {
  const asked got = co_await from.ask(question_of(in, said, with, wanted_by<T>, false), with.stop);
  if constexpr (S)
    if (!got)
      co_return std::nullopt;
  const rows<T> all(std::move(got->came), places_in<T>(*got.operator->()));
  try {
    co_return all.keep(into);
  } catch (const out_of_space&) { // the arena is full, and the statement has been done
  }
  pool::rows_of_no_use(question_of(in, said, with, wanted_by<T>, false), error::no_memory);
}
template <bool S, class... V>
task<given<std::uint64_t, S>> ask_count(pool& from, loan in, statement_text said,
                                        packed<S, V...> with) {
  const asked got = co_await from.ask(question_of(in, said, with, {}, false), with.stop);
  if constexpr (S)
    if (!got)
      co_return std::nullopt;
  co_return got->touched;
}

// Ends the program when its task has gone and nobody has awaited it. Not while an exception takes
// the task along.
class has_to_be_awaited {
public:
  has_to_be_awaited() noexcept = default;
  has_to_be_awaited(has_to_be_awaited&& from) noexcept
      : waits_(std::exchange(from.waits_, false)) {}
  has_to_be_awaited& operator=(has_to_be_awaited&&) = delete;
  ~has_to_be_awaited() {
    if (waits_ && std::uncaught_exceptions() == 0)
      panic("postgres: commit() was called and not awaited, so nothing would be kept: write "
            "co_await in front of it");
  }
  void is_awaited() noexcept { waits_ = false; }

private:
  bool waits_ = true;
};
inline task<void> commit(pool& of, loan in, has_to_be_awaited by) {
  by.is_awaited();
  co_await of.commit(*in.on(), in.number());
}
inline task<void> undo(pool& of, loan in) { co_await of.undo(*in.on(), in.number()); }

} // namespace detail
} // namespace vtr::postgres

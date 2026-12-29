// A connection that takes statements, without I/O: many of them may be on their way at once,
// each is answered in its turn, and one that fails takes no other with it.
//
//   postgres::session line(random_number);             // behind a startup that is ready
//   postgres::exchange mine;                           // one statement and what becomes of it
//   mine.said = ..., mine.values = ..., mine.wanted = ...;
//   line.send(mine, out);                              // line.size_of(mine) bytes for the server
//   const auto got = line.take(message.kind, message.body);
//   if (got.what == session::event::row) keep(message.body);   // good, and wanted
//   if (got.what == session::event::finished) wake(*got.whose);
//
// Each statement is followed by a Sync, so the server ends it by itself: alone it is a whole
// transaction. A literal is prepared once on a connection and then named; the first use sends the
// text, the values and the question for its columns together, so it costs no second way there and
// back. The columns are compared with the program's type once, and each row has its lengths
// looked at before anybody is told of it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vtr/members/members.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/postgres/row_type.hpp>
#include <vtr/postgres/statement.hpp>
#include <vtr/postgres/value.hpp>

namespace vtr::postgres {

// The values of a statement with their types put aside. It looks at them.
struct values_view {
  std::span<const std::uint32_t> types;   // the number of each one's type
  std::span<const std::uint16_t> formats; // 1 for each that goes in the binary form
  const void* of = nullptr;
  std::uint64_t size = 0; // of all, each with the four bytes of its length
  void (*put)(message_writer& out, const void* of) noexcept = nullptr;
};

namespace detail {
template <class... T>
inline constexpr std::array<std::uint32_t, sizeof...(T)> types_of{wire<T>::number...};
template <class... T>
inline constexpr std::array<std::uint16_t, sizeof...(T)> formats_of{(wire<T>::binary ? 1 : 0)...};
} // namespace detail

template <detail::sendable... T>
values_view view_of(const std::tuple<T...>& values) noexcept {
  return {.types = detail::types_of<T...>,
          .formats = detail::formats_of<T...>,
          .of = &values,
          .size = std::apply(
              [](const T&... one) {
                return (std::uint64_t{0} + ... + (4 + std::uint64_t{detail::wire<T>::size(one)}));
              },
              values),
          .put = [](message_writer& out, const void* of) noexcept {
            std::apply([&](const T&... one) { (detail::put_value(out, one), ...); },
                       *static_cast<const std::tuple<T...>*>(of));
          }};
}
// The view looks at the tuple, so not at one that is gone after its line.
template <class... T>
values_view view_of(const std::tuple<T...>&& values) = delete;

namespace detail {
struct plan;
}

// One statement: what is asked, and what becomes of it. Whoever sends it keeps it until its
// session has finished it, or is gone.
class exchange {
public:
  exchange() noexcept = default;
  exchange(const exchange&) = delete;
  exchange& operator=(const exchange&) = delete;

  statement_text said{};
  values_view values;                            // looked at by size_of() and send() alone
  std::span<const detail::wanted_column> wanted; // empty: its rows, if any, are not looked at
  bool one_row = false;                          // more is `too_many_rows`
  const char* begins = nullptr; // the transaction that starts with it: "begin", or with more
  bool commits = false;         // it is COMMIT
  bool only_sync = false;       // no statement: the server says that it is there

  // Once it is finished, or its connection has ended. send() clears them, so an exchange can be
  // sent once more.
  std::optional<error> failure;
  // The failure is the server's refusal, so nothing of the statement was done. A failure without
  // it is one of its rows, which the program cannot take: the statement itself ran, and is kept
  // unless a transaction around it is undone.
  bool nothing_done = false;
  std::uint32_t rows = 0;    // that were good and wanted
  std::uint64_t touched = 0; // as the server counts them: rows given, or changed
  bool undone = false;       // it was COMMIT, and the server has rolled back
  // Nothing of it was done, for a reason that has gone: a plan that the server had dropped or
  // that no longer fitted its table. Send it once more, if it is not in a transaction.
  bool again = false;

  // From here on its rows are not looked at: nobody waits for them.
  void forget_rows() noexcept { wanted = {}; }

  // Where the columns of a row go, once there is a row.
  [[nodiscard]] std::span<const detail::column_place, members::most_members>
  places() const noexcept {
    return places_;
  }

private:
  friend class session;
  // The answers that the server owes, in their order. An error skips to `ready`.
  enum class step : std::uint8_t {
    begin_parsed,
    begin_bound,
    begun,
    closed,
    parsed,
    described,
    columns,
    bound,
    rows,
    ready
  };

  exchange* next_ = nullptr;     // behind it on the connection
  detail::plan* plan_ = nullptr; // null: not kept, so prepared for this once
  std::uint32_t number_ = 0;     // of the plan's name that this one uses
  std::uint32_t closes_ = 0;     // the number of a name that it takes back
  bool prepares_ = false;        // it sends the text
  step at_ = step::ready;
  std::array<detail::column_place, members::most_members> places_{};
};

// The statements on one connection. It does not move.
class session {
public:
  // What a message of the server came to.
  enum class event : std::uint8_t {
    nothing,
    row,      // of `whose`: the message is a DataRow that is good and wanted
    failed,   // `whose` has a failure now, which words() or misfit() explains; its end follows
    finished, // `whose` is over and no longer the session's
    notice,   // words() has it
    // The server ends the connection, and words() has why. `whose`, if there is one, has a
    // failure only if it is known that nothing of it was done; nobody knows of the others.
    ended,
    // That is not what the server may say here, or a setting has changed that this library's
    // statements rest on: the connection is of no use, and what was on its way may be done.
    broken,
  };
  // The same, and for which statement.
  struct taken {
    event what;
    exchange* whose = nullptr;
  };

  // `names` is random, anew for each connection: the names of its prepared statements count from
  // there. A pooler may lend this client a server's connection that others have used, and a name
  // of theirs must not be one of ours.
  explicit session(std::uint64_t names) noexcept : first_name_(names) {}
  session(const session&) = delete;
  session& operator=(const session&) = delete;
  ~session();

  // How many bytes `one` takes, now: ask right before send(). Over `most_message` it cannot be
  // sent.
  static constexpr std::uint64_t most_message = std::uint64_t{1} << 30;
  [[nodiscard]] std::uint64_t size_of(exchange& one) noexcept;
  // Writes it to `out`, which has that room, and counts it among those on their way.
  void send(exchange& one, message_writer& out) noexcept;

  // The next message of the server.
  taken take(char kind, std::span<const std::byte> body) noexcept;

  // What was said in the last message, if that was `failed` by the server, `notice` or `ended`.
  // The texts look into it.
  [[nodiscard]] const server_words& words() const noexcept { return words_; }
  // Why the columns do not fit, when that was the failure.
  [[nodiscard]] const std::optional<detail::mismatch>& misfit() const noexcept { return misfit_; }

  // The statement whose answer comes next, or null.
  [[nodiscard]] exchange* front() noexcept { return first_; }
  [[nodiscard]] std::size_t under_way() const noexcept { return count_; }
  // Takes the front one out, unfinished, for a connection that is gone; null when there is none.
  // It may have been done, unless it has `nothing_done`.
  exchange* give_up() noexcept;

  // Of the last one that finished: whether the connection is in a transaction, open or failed.
  [[nodiscard]] bool in_transaction() const noexcept { return status_ != 'I'; }
  // Whether it is in one of which nothing can be kept any more.
  [[nodiscard]] bool transaction_failed() const noexcept { return status_ == 'E'; }

private:
  using step = exchange::step;

  taken fail(exchange& one, error code) noexcept;
  taken take_error(std::span<const std::byte> body) noexcept;
  taken take_row(exchange& one, std::span<const std::byte> body) noexcept;
  taken take_columns(exchange& one, std::span<const std::byte> body, bool any) noexcept;
  taken bind(exchange& one) noexcept;
  taken finish(std::span<const std::byte> body) noexcept;
  void go_on(exchange& one) noexcept;
  void append(exchange& one) noexcept;

  detail::plan* find(const exchange& one) noexcept;
  bool grow() noexcept;

  exchange* first_ = nullptr; // on their way, in the order in which they are answered
  exchange* last_ = nullptr;
  std::size_t count_ = 0;
  // The statements that this connection has prepared, by their hash: a power of two of places.
  detail::plan** plans_ = nullptr;
  std::uint32_t places_ = 0;
  std::uint32_t kept_ = 0;
  std::uint32_t names_ = 0; // given so far
  std::uint64_t first_name_;
  server_words words_{};
  std::optional<detail::mismatch> misfit_;
  char status_ = 'I';
};

} // namespace vtr::postgres

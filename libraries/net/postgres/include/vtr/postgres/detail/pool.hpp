// The connections of a database and who gets which. All of it on one core.
//
// A single statement goes to a connection that owes nothing, and never to one that a transaction
// has. When there is none, one is opened for each who waits, up to the most, and whichever is
// free first serves the first who waits: a slow statement holds up nobody whom a new connection
// can serve. When no more can come, statements go behind others, where the fewest are, and at most
// `most_on_one` on a connection. A transaction gets a connection of its own by the same rules. One
// connection is never lent, so that a program which asks for a single statement inside of its
// transaction does not wait for itself; only a pool that can have no second connection lends its
// one.
//
// All others wait here, and are served in the order in which they came, single statements and
// transactions alike. What is on a connection already is not taken off it again: without the limit
// thousands would stand on the one that is not lent, and whoever comes when another one is given
// back would pass them.
//
// The first connection is opened alone, and so is the first one after a failure: when a server is
// away, whoever asks meanwhile shares the try, and its failure. A connection on which nothing has
// come for half a minute has to show that its server is there before it gets a statement: what is
// sent to a machine that is gone is a statement of which nobody knows more. After five minutes
// without use it is closed.
//
// Who waits, for what, and what ends it, all within the database's limit:
//
//   a single statement, for a connection that takes one   as many are woken as have a place, and
//                                                         look again; the places are kept for them
//   a transaction, for a connection of its own            it is handed over
//   both, when no connection can be opened                they fail with the reason
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/quiet_timer.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/postgres/config.hpp>
#include <vtr/postgres/detail/line.hpp>
#include <vtr/postgres/sign_in.hpp>
#include <vtr/postgres/startup.hpp>
#include <vtr/postgres/statement.hpp>
#include <vtr/time/time.hpp>

namespace vtr::postgres {

namespace detail {

// Who the connections are, shared by the pool and its lines. The texts lie behind the head.
struct credentials {
  std::uint32_t users = 1;
  std::size_t bytes = 0; // of the texts
  identity who;
  std::string_view host;
  std::uint16_t port = 5432;
  scram_keys keys;

  // Throws: invalid_argument (bad_address); out_of_space (no_memory).
  static credentials* make(const database_config& from);
  void let_go() noexcept;
};

// What needs the program's network, whose type the pool does not know.
struct network_calls {
  void* net;
  bool (*random)(void* net, std::span<std::byte> out) noexcept; // false: there are none
  bool (*open)(void* net, line& on) noexcept;   // starts the driver; false without memory
  bool (*cancel)(void* net, line& on) noexcept; // asks the server to give up what runs there
};

// A request that this owns, or none.
class asked {
public:
  asked() noexcept = default;
  asked(line& on, request& what) noexcept : on_(&on), what_(&what) {}
  asked(asked&& from) noexcept : on_(from.on_), what_(std::exchange(from.what_, nullptr)) {}
  asked& operator=(asked&& from) noexcept {
    asked old(std::move(*this));
    on_ = from.on_;
    what_ = std::exchange(from.what_, nullptr);
    return *this;
  }
  ~asked() {
    if (what_ == nullptr)
      return;
    if (what_->over.is_set())
      what_->free();
    else
      on_->leave(*what_); // which is there as long as the request is on it
  }
  explicit operator bool() const noexcept { return what_ != nullptr; }
  request* operator->() const noexcept { return what_; }

private:
  line* on_ = nullptr;
  request* what_ = nullptr;
};

// What ask() is given.
struct question {
  statement_text said;
  values_view values = {};
  std::span<const wanted_column> wanted = {};
  bool one_row = false;
  line* in = nullptr;     // of a transaction; null for a single statement
  std::uint32_t loan = 0; // its number there
  bool commits = false;
};
inline bool only_reads(const question& what) noexcept {
  return what.said.effect == statement_effect::reads;
}

struct batched; // a statement of a batch, batch.hpp

// Counts a call for as long as its frame is there.
class inside {
public:
  explicit inside(std::size_t& calls) noexcept : calls_(&calls) { ++calls; }
  inside(const inside&) = delete;
  inside& operator=(const inside&) = delete;
  ~inside() { --*calls_; }

private:
  std::size_t* calls_;
};

// Around what makes the task of a statement: when that throws, since there is no memory for a
// frame, the statement is missing in its transaction, whose COMMIT may be next to it already. So
// the transaction can only be undone.
class missing_unless_made {
public:
  // `in` is null for a statement that stands alone.
  missing_unless_made(line* in, std::uint32_t loan) noexcept : in_(in), loan_(loan) {}
  missing_unless_made(const missing_unless_made&) = delete;
  missing_unless_made& operator=(const missing_unless_made&) = delete;
  ~missing_unless_made() {
    if (in_ != nullptr && in_->loan().number == loan_)
      in_->loan().failed = true;
  }
  void made() noexcept { in_ = nullptr; }

private:
  line* in_;
  std::uint32_t loan_;
};

// Ends the program with these words when its task has gone and nobody has awaited it. Not while an
// exception takes the task along.
class has_to_be_awaited {
public:
  explicit has_to_be_awaited(const char* words) noexcept : words_(words) {}
  has_to_be_awaited(has_to_be_awaited&& from) noexcept
      : words_(std::exchange(from.words_, nullptr)) {}
  has_to_be_awaited& operator=(has_to_be_awaited&&) = delete;
  ~has_to_be_awaited() {
    if (words_ != nullptr && std::uncaught_exceptions() == 0)
      panic(words_);
  }
  void is_awaited() noexcept { words_ = nullptr; }

private:
  const char* words_;
};

class pool {
public:
  // Throws: as credentials::make; invalid_argument (bad_config) for a config that asks for no
  // connection or no time.
  pool(exec::executor& loop, const network_calls& net, const database_config& how,
       std::uint32_t connections);
  pool(const pool&) = delete;
  pool& operator=(const pool&) = delete;
  ~pool();

  // Sends a statement and waits for its end. Empty when `stop` came first. Throws every error of
  // the list in error.hpp, but not for rows that are fewer or more than wanted.
  task<asked> ask(question what, io::cancel_token stop);
  // Sends all of them on one connection, in one piece, and waits for the last one's answer
  // (batch.cpp). They and `into`, which takes the answers, stay until then. False when `stop` came
  // before it. Each is over afterwards, well or with its failure, and the first failure is thrown,
  // but not when `stop` came first.
  task<bool> ask_many(batched* first, alloc::arena& into, io::cancel_token stop,
                      has_to_be_awaited by);
  // A connection for a transaction, lent, with a share that the caller lets go; null when `stop`
  // came first. Throws: what is wrong with the way to the server; connection_failure
  // (timed_out).
  task<line*> borrow(const char* begin, io::cancel_token stop);
  // Commits the transaction, whose loan this is. Throws: as ask, and state_conflict
  // (transaction_failed).
  task<void> commit(line& in, std::uint32_t loan);
  // Undoes it, and waits until the server has let go of its locks, or `within`.
  task<void> undo(line& in, std::uint32_t loan);
  // Throws what is to be said of a statement that ran and whose rows the program cannot take:
  // `why` when nothing of it is kept or it only reads, else kept_unread.
  [[noreturn]] static void rows_of_no_use(const question& what, error why);

  [[nodiscard]] database_stats stats() const noexcept;

  // --- for the lines --------------------------------------------------------------------------

  [[nodiscard]] exec::executor& loop() noexcept { return *loop_; }
  [[nodiscard]] time::duration within() const noexcept { return within_; }
  void opened(line& which) noexcept;
  void not_opened(const opening_failure& why) noexcept;
  void gone(line& which, bool was_opening) noexcept;
  // Somebody who waits may go on now.
  void settle() noexcept;
  // A line gave no sign of life. It ends, and so do the others that nobody has heard of for as
  // long: they lead to the same machine, and to ask one after the other takes a second each.
  void silent(line& which) noexcept;
  // The most statements under way on a connection that many share. Each is one that a younger
  // statement on another connection may pass, and more of them save nothing: with half as many a
  // statement costs 1 % more instructions, with twice as many no fewer (README, Benchmarks).
  static constexpr std::size_t most_on_one = 64;
  // A line has got an answer and owes `left` still. Those that wait are let on in lots, when half
  // of the places are free: to look who comes next costs a walk over all lines.
  void answered(std::size_t left) noexcept {
    if ((left == 0 || left == most_on_one / 2) && !nobody_waits())
      settle();
  }
  bool cancel(line& on) noexcept { return net_.cancel(net_.net, on); }
  void count_behind() noexcept { ++stats_.behind; }
  void count_notice() noexcept { ++stats_.notices; }
  void count_left() noexcept { ++stats_.left_in_transaction; }
  // Keeps a line of words for a while; gives its number, never 0 but without memory.
  std::uint32_t tell(std::string_view words) noexcept;
  // The words that were kept last; empty when nothing went wrong yet.
  [[nodiscard]] std::string_view last_words() const noexcept;

private:
  // Somebody who waits for a connection, in the frame of wait().
  struct waiter : list_hook {
    waiter(pool& in, std::uint64_t place) noexcept : of(&in), turn(place), woken(*in.loop_) {}
    ~waiter();
    // Gives back the place that is kept for it, if there is one.
    void leave_place() noexcept;
    pool* of;
    std::uint64_t turn; // the lowest is the next one, of singles_ and transactions_ together
    sync::event woken;
    bool resumed = false;  // behind its wait
    bool expected = false; // a single statement: woken, and counted in expected_
    line* got = nullptr;   // for a transaction: lent, and not taken yet
    std::optional<opening_failure> failed;
  };
  using waiters = intrusive_list<waiter>;

  // What the lines are up to.
  struct survey {
    // Of those that take a statement the one that owes least, and of several the one whose first
    // statement is youngest: an old one is a slow one.
    line* best = nullptr;
    line* stale = nullptr;    // one that has to show first that it is alive
    std::uint32_t idle = 0;   // take a statement and owe nothing
    std::uint32_t room = 0;   // statements that can go to them, up to most_on_one each
    std::uint32_t there = 0;  // not lent, and good for a statement, now or when they were asked
    std::uint32_t coming = 0; // being opened, or asked whether they are alive
  };
  survey look_around() noexcept;
  [[nodiscard]] bool more_can_come(const survey& now) const noexcept {
    return now.coming != 0 || now.stale != nullptr || may_open();
  }
  // The line for a single statement; null: wait.
  line* choose() noexcept;
  // How many more single statements can go to a line now, beside those that are expected.
  std::uint32_t places() noexcept;
  // The line that can be lent now, or null.
  line* lendable() noexcept;
  // Lends lines and gives places to those that wait, by their turn, as long as there are some.
  void serve_in_turn() noexcept;
  [[nodiscard]] bool nobody_waits() const noexcept {
    return singles_.empty() && transactions_.empty();
  }
  // How many wait, counted up to the most connections.
  [[nodiscard]] std::uint32_t waiting() const noexcept;
  [[nodiscard]] bool may_open() const noexcept;
  // Only when may_open().
  void open_one() noexcept;
  // Closes the lines that nobody has used for minutes, and comes back for the next one.
  void close_idle() noexcept;
  // Who comes a second time, since the place it was woken for has gone or its statement has to be
  // sent once more, keeps its `turn`.
  task<line*> wait(waiters& among, std::uint64_t turn, time::instant end, io::cancel_token stop);
  static void fail_all(waiters& among, const opening_failure& why) noexcept;
  task<asked> ask_now(question what, io::cancel_token stop);
  static void look_at(line& in, std::uint32_t loan);
  asked put(line& on, const question& what);
  static bool undone(const question& what) noexcept;
  static error why_no_use(const question& what, error why) noexcept;
  static std::optional<error> judge(const request& one, const question& what,
                                    bool may_repeat) noexcept;
  // Of ask_many().
  request* put_all(line& on, batched* first) noexcept;
  void take_all(line& on, batched* first, alloc::arena& into, bool& forgotten) noexcept;

  exec::executor* loop_;
  network_calls net_;
  credentials* who_;
  std::uint32_t most_;
  time::duration within_;

  intrusive_list<line> lines_;    // each until it has ended
  std::uint32_t count_ = 0;       // of them
  std::uint32_t opening_ = 0;     // of them, not signed in yet
  bool careful_ = true;           // none was opened since the last failure: one at a time
  time::instant refused_until_{}; // no more are opened beside those that there are
  waiters singles_;               // by their turns, as the next
  waiters transactions_;          // the same
  std::uint64_t turns_ = 0;       // given out, each to a call for as long as it takes
  std::uint32_t expected_ = 0;    // single statements that were woken and have not run since
  std::size_t calls_ = 0;         // whose frames are there, waiting or not
  exec::quiet_timer retry_;       // at refused_until_, while somebody waits
  exec::quiet_timer tidy_;        // close_idle(), from the first line on
  database_stats stats_;

  // The last words of the server, for who asks why something failed.
  struct told {
    std::uint32_t number = 0;
    std::uint32_t size = 0;
    std::array<char, 504> text;
  };
  static constexpr std::size_t most_told = 32;
  told* told_ = nullptr; // from the first one on
  std::uint32_t told_count_ = 0;
};

} // namespace detail
} // namespace vtr::postgres

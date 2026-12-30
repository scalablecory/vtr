// One connection of a database, without its stream: what waits to be sent, what came, the
// statements on their way and who waits for them. The driver (drive.hpp) moves the bytes; the
// pool (pool.hpp) chooses the connection.
//
// Who holds a line: its driver, from its start to its end; a cancel request about it; and the
// transaction that it is lent to. The last one frees it.
//
// How a request ends, and who frees it:
//
//   the server answered it       the line sets `over`; the caller frees it
//   the line ended               the same, with `unsent` or `lost`
//   the caller left before that  it is `abandoned`, and the line frees it when it is over
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/postgres/answer.hpp>
#include <vtr/postgres/detail/block.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/session.hpp>
#include <vtr/postgres/startup.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::postgres::detail {

class line;
class pool;

// A statement and who waits for it, from default_pool.
struct request : exchange {
  explicit request(exec::executor& loop) noexcept : over(loop) {}

  // How it ended.
  enum class end : std::uint8_t {
    answered, // by the server: `failure` and `nothing_done` say what it was
    unsent,   // its line ended before any of it was given to the stream
    lost,     // its line ended behind that, for `reason`: nobody knows what became of it
  };

  sync::event over;
  end how = end::answered;
  error reason = error::connection_lost;
  bool abandoned = false; // nobody waits
  std::uint32_t loan = 0; // of the line that it is in; 0: it stands alone
  std::uint32_t told = 0; // what the server said of its failure, in the pool's list
  std::uint64_t at = 0;   // its first byte, counted from the connection's first statement
  raw_rows came;

  static request* make(exec::executor& loop) noexcept;
  void free() noexcept;
};

// Resumes its one waiter at once, inside ring(): what is asked for goes out in the turn in which
// it was asked for.
class doorbell {
public:
  void ring() noexcept {
    rung_ = true;
    if (waiter_)
      std::exchange(waiter_, {}).resume();
  }
  // The same at the loop's next turn, for who must not be overtaken by the waiter.
  void ring_later(exec::executor& loop) noexcept {
    rung_ = true;
    if (!waiter_)
      return;
    node_.handle = std::exchange(waiter_, {});
    loop.post(node_);
  }
  struct awaiter {
    doorbell* bell;
    [[nodiscard]] bool await_ready() const noexcept { return bell->rung_; }
    void await_suspend(std::coroutine_handle<> waiter) const noexcept { bell->waiter_ = waiter; }
    void await_resume() const noexcept { bell->rung_ = false; }
  };
  // Until it has rung since the last wait. Whoever waits is not destroyed while it does.
  [[nodiscard]] awaiter wait() noexcept { return {this}; }

private:
  std::coroutine_handle<> waiter_;
  exec::schedule_node node_{};
  bool rung_ = false;
};

// Bytes in one piece, from default_pool, that grows. Mirrored in
// libraries/net/memcached/include/vtr/memcached/detail/buffers.hpp: change both.
class out_bytes {
public:
  out_bytes() noexcept = default;
  out_bytes(const out_bytes&) = delete;
  out_bytes& operator=(const out_bytes&) = delete;
  ~out_bytes() { drop(); }

  // Room for `count` more behind what is there; empty without memory.
  std::span<std::byte> more(std::size_t count) noexcept;
  void added(std::size_t count) noexcept { size_ += count; }
  [[nodiscard]] std::span<std::byte> all() const noexcept { return {bytes_, size_}; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  // Forgets the bytes. The memory stays, but for that of an unusually large piece.
  void clear() noexcept;
  void swap(out_bytes& with) noexcept {
    std::swap(bytes_, with.bytes_);
    std::swap(size_, with.size_);
    std::swap(room_, with.room_);
  }

private:
  static constexpr std::size_t kept = 65536;
  void drop() noexcept;

  std::byte* bytes_ = nullptr;
  std::size_t size_ = 0, room_ = 0;
};

// Why there is no connection: a failure of this library's, or of net::connect's.
struct opening_failure {
  error code = error::nobody_answers;
  const error_domain* domain = nullptr; // of net::connect's, with the two below
  errc general{};
  std::uint16_t detail = 0;
  std::uint32_t told = 0;
  [[noreturn]] void raise() const;
};

// What the lines of a pool need when it has gone, too: they end after it.
struct credentials;

class line : public list_hook {
public:
  // `names` is random, for its session. Null without memory.
  static line* make(pool& of, credentials& who, std::uint64_t names) noexcept;
  line(const line&) = delete;
  line& operator=(const line&) = delete;

  // --- for the driver -------------------------------------------------------------------------

  [[nodiscard]] credentials& who() noexcept { return *who_; }
  // Asked for when the line is to end: every operation on its stream takes this token.
  [[nodiscard]] io::cancel_token over() noexcept { return over_.token(); }
  receive_buffer in;
  // Room for the next read. Empty without memory: then the line ends.
  std::span<std::byte> room() noexcept;
  // The sign-in is over, well or not; of several reasons why not the first one counts. False: the
  // line is not wanted any more. `told` are the server's words, if it had any.
  bool ready(std::optional<startup::cancel_key> key) noexcept;
  void not_ready(opening_failure why, const server_words& told = {}) noexcept;
  // Takes the messages that came; false: the line ends.
  bool take_messages() noexcept;
  // The bytes to be sent now, which are the driver's until sent(). Empty: wait for `bell`.
  std::span<std::byte> to_send() noexcept;
  void sent() noexcept { going_.clear(); }
  doorbell bell;
  // Nothing can be sent any more. What the server has said already is still worth reading.
  void take_no_more() noexcept { state_ = state::closing; }
  // The line is to end: nothing is read or sent any more.
  void close() noexcept;
  [[nodiscard]] bool closing() const noexcept { return state_ == state::closing; }
  // The driver has ended, and the stream is gone.
  void ended() noexcept;
  // The cancel request that the pool sent has ended. `in_doubt`: it was sent, and nobody knows
  // whether the server has acted on it yet.
  void cancel_ended(bool in_doubt) noexcept;
  [[nodiscard]] std::optional<startup::cancel_key> key() const noexcept { return key_; }

  // --- for the pool ---------------------------------------------------------------------------

  // A statement can go to it.
  [[nodiscard]] bool takes() const noexcept {
    return state_ == state::ready && !stuck_ && !canceling_ && !looking_ && !stale();
  }
  // It owes nothing, is nobody's, and nothing has come on it for that long.
  [[nodiscard]] bool idle_for(time::duration time) const noexcept;
  // The same for so long that its server may be gone.
  [[nodiscard]] bool stale() const noexcept;
  [[nodiscard]] time::instant heard() const noexcept { return heard_; }
  // Asks the server for a sign of life. The line takes nothing until that has come, and ends when
  // it does not.
  void look_alive() noexcept;
  [[nodiscard]] bool looking() const noexcept { return looking_; }
  [[nodiscard]] bool is_ready() const noexcept { return state_ == state::ready; }
  [[nodiscard]] bool opening() const noexcept { return state_ == state::opening; }
  [[nodiscard]] bool lent() const noexcept { return lent_; }
  [[nodiscard]] std::size_t under_way() const noexcept { return session_.under_way(); }
  // Since when the first of them is the first: one that runs for long already may do so for longer.
  [[nodiscard]] time::instant front_since() const noexcept { return front_since_; }
  // When nobody waits for anything on it, asks the server to give up what runs. What is sent
  // meanwhile stays here until the request has ended.
  void give_up_abandoned() noexcept;
  // Sends it, now or behind what is being sent. The line takes it, or says why not, and then it
  // is still the caller's.
  std::optional<error> send(request& one) noexcept;
  // The same without sending it yet: `bell` has to ring behind the last one. `follows`: one of the
  // same caller stands in front of it already.
  std::optional<error> add(request& one, bool follows) noexcept;
  // Its caller leaves. The line frees it, now or when it is over.
  void leave(request& one) noexcept;
  // The pool goes: the line ends by itself.
  void orphan() noexcept;

  // --- for a transaction ----------------------------------------------------------------------

  // The line is one transaction's alone, until give_back(). The loan counts as one who holds.
  void lend(const char* begin) noexcept;
  struct loan_state {
    std::uint32_t number = 0;    // of this loan; 0 is none
    const char* begin = nullptr; // to be sent with the first statement; null: it was
    // A statement in it was refused, or never sent, or its answer is not known or of no use: it
    // can only be undone.
    bool failed = false;
  };
  [[nodiscard]] loan_state& loan() noexcept { return loan_; }
  // The transaction has sent its end, or has never begun.
  void give_back() noexcept;
  // The same behind its COMMIT.
  void commit_sent() noexcept;
  // That COMMIT did not do what it should, or nobody heard of it.
  void commit_failed(std::uint32_t number) noexcept {
    if (kept_ == number)
      kept_ = 0;
  }
  // Whether that loan ended with a COMMIT that went well, or is on its way. Known of the last one.
  [[nodiscard]] bool was_kept(std::uint32_t number) const noexcept { return kept_ == number; }
  // Ends a transaction that has begun, and gives the line back. Nobody waits for the answer.
  void roll_back() noexcept;
  // Sends the end of a transaction that has begun; null when there is nothing to wait for: it
  // had not, or the line ends and takes it along.
  request* send_rollback() noexcept;
  void hold() noexcept { ++holders_; }
  void let_go() noexcept;

private:
  enum class state : std::uint8_t { opening, ready, closing };

  line(pool& of, credentials& who, std::uint64_t names) noexcept;
  ~line();

  bool take(char kind, std::span<const std::byte> body, std::size_t at) noexcept;
  void finish(request& one, request::end how) noexcept;
  void words_of(request& one) noexcept;
  std::uint32_t tell(const server_words& words) noexcept;

  // Looks after a line on which somebody has left: see look().
  static void time_came(exec::timer* self) noexcept;
  void look() noexcept;
  [[nodiscard]] bool all_for_nobody() const noexcept;

  // The line's timer, which finds the line that it is in.
  struct watch : exec::timer {
    line* of;
  };

  pool* pool_; // null when it has gone
  exec::executor* loop_;
  credentials* who_;
  std::uint32_t holders_ = 1; // the driver
  state state_ = state::opening;
  error reason_ = error::connection_lost; // why it ends
  bool refused_ = false;                  // not_ready() has said why
  bool lent_ = false;
  bool stuck_ = false;     // an abandoned statement runs on and on: nothing more is sent
  bool canceling_ = false; // a cancel request is on its way: it must not hit the next statement
  bool looking_ = false;   // look_alive() waits for its answer
  time::instant heard_{};  // when something came last
  time::instant front_since_{};
  loan_state loan_;
  std::uint32_t loans_ = 0;
  std::uint32_t kept_ = 0;    // see was_kept()
  std::uint32_t sent_in_ = 0; // the loan in which something was sent last; 0: in none

  session session_;
  std::uint64_t finished_ = 0; // statements
  std::size_t abandoned_ = 0;  // under way, with nobody waiting
  std::uint64_t seen_ = 0;     // finished_ when the timer was armed
  watch watch_;

  out_bytes gathers_;       // what waits for the write that is under way
  out_bytes going_;         // what is being written
  std::uint64_t added_ = 0; // bytes put into gathers_ since the start
  std::uint64_t given_ = 0; // of them, those that the stream was given
  std::optional<startup::cancel_key> key_;
  io::cancel_source over_;
};

} // namespace vtr::postgres::detail

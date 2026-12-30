// One connection of a cache, without its stream: what is to be sent, what came, and what the server
// owes. The driver (drive.hpp) moves the bytes; the keeper (keeper.hpp) opens the next one.
//
// Its driver holds a line, from its start to its end. The keeper has it until close(), whoever
// calls that; from then on it ends by itself, and may outlive the cache.
//
// A command has a place in the list of what is owed from send() until its answer, or the line's
// end. The call that waits for it lies in its caller's frame, and leaves the place when it goes:
// the answer is read there and dropped, so nobody else can get it.
//
// What a line holds has these bounds. A call waits for `within`. Once the server owes an answer for
// that long the line is late: the keeper sends no get on it, or a server that gets more than it can
// answer would give each answer too late. What changes something is sent, since it does good when
// it comes late. When the server also said nothing for that long the line is quiet: nothing more is
// sent on it. It is quiet too while the oldest answer is late by `patience` as well, whatever
// comes: so the list does not grow behind a server that says a little from time to time. The line
// ends when no answer was completed for `within` and `patience`. A fill is not taken while a write
// has been under way for a quarter of `within`, nor while more waits than one of the largest
// values. So of values there are never more here than two of the largest, and as much again on its
// way.
//
// An answer can be late because the program itself computed: then it is there and was not read. So
// before the line ends it looks twice, half a `patience` apart, and a look that comes later than
// its time by as much is a first one again.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/intrusive.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/memcached/detail/buffers.hpp>
#include <vtr/memcached/error.hpp>
#include <vtr/memcached/found.hpp>
#include <vtr/memcached/wire.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::memcached::detail {

class keeper;
class line;

// How much longer than a caller a line waits for an answer. A server that stood still for less
// goes on where it was, on the same connection.
inline constexpr time::duration patience = time::seconds(1);
// How long a connection may take to open: a lost packet costs a second, a slow name server more.
inline constexpr time::duration most_opening = time::seconds(5);

// Where the server is.
struct place {
  static constexpr std::size_t most_host = 253; // a name in the DNS has no more
  std::array<char, most_host> letters{};
  std::uint8_t letter_count = 0;
  std::uint16_t port = 11211;
  [[nodiscard]] std::string_view host() const noexcept { return {letters.data(), letter_count}; }
};
// Nothing when it is none.
std::optional<place> place_of(std::string_view address) noexcept;

// Somebody who waits for an answer. When it goes before that, the line hears of it.
class call {
public:
  // `key` stays while this waits.
  call(exec::executor& loop, std::string_view key) noexcept : key_(key), over_(loop) {}
  call(const call&) = delete;
  call& operator=(const call&) = delete;
  inline ~call();

  // Until the answer, or the end of the line or of the time for it; or until `stop` is.
  auto wait(io::cancel_token stop) noexcept { return over_.wait(stop); }
  // What the server said; `more` when it said nothing in time.
  [[nodiscard]] answer::kind said() const noexcept { return said_; }
  held_bytes value;            // of a get
  open_place* place = nullptr; // where a get wants its place put, if it is given one

private:
  friend class line;
  std::string_view key_;
  sync::event over_;
  line* on_ = nullptr; // while it waits
  std::uint32_t number_ = 0;
  answer::kind said_ = answer::kind::more;
};

class line {
public:
  // Null without memory.
  static line* make(keeper& of) noexcept;
  line(const line&) = delete;
  line& operator=(const line&) = delete;

  // --- for the driver -------------------------------------------------------------------------

  [[nodiscard]] const place& where() const noexcept { return where_; }
  // Asked for when the line is to end: every operation on its stream takes this token.
  [[nodiscard]] io::cancel_token over() noexcept { return over_.token(); }
  // There is a stream.
  void opened() noexcept;
  // Room for the next read. Empty without memory: then the line is closed.
  std::span<std::byte> room() noexcept;
  // Takes what came into it; false when that ends the line, which is closed then.
  bool came(std::size_t bytes) noexcept;
  // The bytes to be sent now, which are the driver's until sent(). Empty: wait for `bell`.
  std::span<std::byte> to_send() noexcept;
  void sent() noexcept { going_.clear(); }
  sync::event bell; // set when there may be something to send, or the line is closed
  [[nodiscard]] bool closing() const noexcept { return of_ == nullptr; }
  // The driver has ended, and the stream is gone. The line is, too.
  void ended() noexcept;

  // --- for both -------------------------------------------------------------------------------

  // Nothing is read or sent any more, and nobody waits any longer. The keeper lets go of it.
  // Does nothing to one that is closed.
  void close(trouble why) noexcept;

  // --- for the keeper -------------------------------------------------------------------------

  // The server has answered: it is there, and it is a memcached.
  [[nodiscard]] bool proven() const noexcept { return proven_; }
  [[nodiscard]] bool is_open() const noexcept { return open_; }
  // It owes the answer to a call, whether somebody waits for that or not.
  [[nodiscard]] bool is_busy() const noexcept { return owes_.size() > (proven_ ? 0U : 1U); }
  // The oldest answer is late, so one to a get asked now would come late too, most likely.
  [[nodiscard]] bool is_late() noexcept;
  // Nothing at all is to be sent now.
  [[nodiscard]] bool is_quiet() noexcept;
  // It takes no value now: what is being written does not get away, or more waits already than one
  // of the largest values.
  [[nodiscard]] bool is_stuck() const noexcept;
  [[nodiscard]] const keeper* of() const noexcept { return of_; }
  // Puts a command behind the others; `value` belongs to a fill. `who` waits for the answer;
  // null: nobody does. False without memory: then nothing has changed.
  bool send(command what, std::span<const std::byte> value, call* who) noexcept;
  // Its caller goes.
  void leave(call& who) noexcept;
  // The server is told that nobody fills this place, and nobody waits for its answer. It ends
  // that place alone: another one under the same key, or a value, has another token.
  void give_back(std::string_view key, std::uint64_t token) noexcept;

private:
  // What the server owes.
  struct owed {
    call* who = nullptr; // null when nobody waits any more
    time::instant since{};
    command::kind what = command::kind::alive;
  };

  explicit line(keeper& of) noexcept;
  ~line() { loop_->disarm(watch_); }

  bool take(const answer& got) noexcept;
  void give(owed& to, answer::kind said) noexcept;
  void count_wait(const owed& of) noexcept;
  static bool fits(command::kind asked, answer::kind got) noexcept;
  static void time_came(exec::timer* self) noexcept;
  void look() noexcept;

  // The line's timer, which finds the line that it is in.
  struct watch : exec::timer {
    line* of;
  };

  keeper* of_; // null once it is closed
  exec::executor* loop_;
  place where_;
  time::duration within_;
  std::size_t largest_value_;
  bool open_ = false;   // there is a stream
  time::instant start_; // when it was made, and from open_ on when it was opened
  bool proven_ = false; // it said that it is alive
  bool useful_ = false; // it answered a call
  time::instant heard_; // when something came last; at first when the line was made
  time::instant answered_ = time::instant::min(); // when an answer was complete last
  time::instant doubted_ = time::instant::min();  // the end that look() has seen coming, and when
  time::instant gives_up_{};                      // it ends the line, if that is still its end
  time::instant writes_;                          // when the write that is under way began
  watch watch_;                                   // set while anything is owed: see look()

  intrusive_list<open_place> places_; // that were given on it, and are neither used nor given back
  growing_ring<owed> owes_;           // in the order in which the answers come
  std::uint32_t first_ = 0;           // the number of its first
  std::size_t late_ = 0;              // of them, the first ones, for which nobody waits any more
  receive_buffer in_;
  std::uint64_t skips_ = 0; // bytes of a value that is too large
  std::size_t wants_ = 0;   // the size of the answer that has begun, when it is known
  out_bytes gathers_;       // what waits for the write that is under way
  out_bytes going_;         // what is being written
  io::cancel_source over_;
};

inline call::~call() {
  if (on_ != nullptr)
    on_->leave(*this);
}

} // namespace vtr::memcached::detail

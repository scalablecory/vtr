// What a cache is without the type of its network: the connection that there is, and when the next
// one is opened.
//
// A server that was not reached, stayed silent, or ended the connection before it answered a call
// is away: for `rest` nothing is asked. The first call after that opens a connection and does not
// wait for it, nor does any other, until the server has answered on it. So a server that is away
// costs a wait only those who asked when it went; and those who have to know, as at a sign-out:
// remove_surely waits for the connection that is being opened. One that ended a connection on which
// it had answered a call was started again, most often: it is asked at once, and calls wait for
// that connection.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/memcached/config.hpp>
#include <vtr/memcached/detail/line.hpp>
#include <vtr/memcached/entry.hpp>
#include <vtr/memcached/found.hpp>
#include <vtr/memcached/wire.hpp>
#include <vtr/time/time.hpp>

namespace vtr::memcached::detail {

// What needs the program's network, whose type the keeper does not know.
struct network_calls {
  void* net;
  bool (*open)(void* net, line& on) noexcept; // starts the driver; false without memory
  void (*tell)(void* net, std::string_view line) noexcept; // to the console; null: there is none
};

// How long a server that is away is left alone.
inline constexpr time::duration rest = time::seconds(1);
// How long the place of what is not there is kept for who was told so. Within this a program has
// to have found out, or what it found is not kept.
inline constexpr std::uint32_t place_seconds = 10;

class keeper {
public:
  // Throws: invalid_argument (bad_config, bad_address).
  keeper(exec::executor& loop, const network_calls& net, const cache_config& how);
  keeper(const keeper&) = delete;
  keeper& operator=(const keeper&) = delete;
  ~keeper();

  // Counts a call from the making of its task to the end of its frame, begun or not.
  class inside {
  public:
    explicit inside(keeper& in) noexcept : count_(&in.inside_) { ++*count_; }
    inside(inside&& from) noexcept : count_(std::exchange(from.count_, nullptr)) {}
    inside& operator=(inside&&) = delete;
    ~inside() {
      if (count_ != nullptr)
        --*count_;
    }

  private:
    std::size_t* count_;
  };

  // The calls throw invalid_argument (bad_key), but for the fill.
  task<fillable> get(inside here, key_text key, io::cancel_token stop);
  task<found> find(inside here, key_text key, io::cancel_token stop);
  task<bool> fill(inside here, open_place place, value_view value, keep_time keep_for,
                  io::cancel_token stop);
  // `surely`: it waits for the connection that is being opened, also behind a time without one.
  task<removal> remove(inside here, key_text key, io::cancel_token stop, bool surely = false);
  // Throws also: connection_failure (not_confirmed).
  task<void> remove_surely(inside here, key_text key);
  // What a get gave the right to fill, or nothing; it is taken out.
  static open_place given_with(const fillable& none) noexcept { return std::move(none.place_); }

  [[nodiscard]] cache_stats stats() const noexcept;

  // --- for the line ---------------------------------------------------------------------------

  [[nodiscard]] exec::executor& loop() noexcept { return *loop_; }
  [[nodiscard]] const place& where() const noexcept { return where_; }
  [[nodiscard]] time::duration within() const noexcept { return within_; }
  [[nodiscard]] std::size_t largest_value() const noexcept { return largest_value_; }
  void answered() noexcept; // for the first time on this connection
  // `was_useful`: a call was answered on it.
  void gone(bool was_useful, trouble why) noexcept;
  void waited(time::duration time) noexcept { counts_.waited_for += time; }

private:
  // Sends it, if there is a connection for it. False: there is none.
  bool ask(const command& what, std::span<const std::byte> value, call& who,
           bool surely = false) noexcept;
  answer::kind said(const call& who, io::cancel_token stop) noexcept;
  // The connection that a call can go to, or null. Opens one when it is time. `waits`: the call
  // would rather wait for a doubtful one than not be sent.
  line* now(bool waits) noexcept;
  void open() noexcept;
  void tell(trouble why) noexcept;

  exec::executor* loop_;
  network_calls net_;
  place where_;
  time::duration within_;
  std::size_t largest_value_;

  line* line_ = nullptr;  // not closed
  bool doubtful_ = false; // the server was away: calls wait for no connection
  time::instant away_until_ = time::instant::min();
  bool told_ = false; // the console knows that it was away, and not that it is back
  time::instant silent_until_ = time::instant::min(); // the console hears of no other time away
  std::size_t inside_ = 0;                            // calls whose frames are there
  cache_stats counts_;                                // without `connected`
};

} // namespace vtr::memcached::detail

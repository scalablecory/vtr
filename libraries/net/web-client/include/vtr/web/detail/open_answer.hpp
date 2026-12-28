// What a web::answer stands for: the part that does not know which network it came over
// (vtr/web/answer.hpp). The rest is detail/exchange.hpp.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/client_error.hpp>
#include <vtr/web/detail/kept_text.hpp>

namespace vtr::web::detail {

// Throws `code` as the kind that its errc belongs to.
[[noreturn]] void raise_error(error code);
// Throws a failure of net::connect or tls::connect again as web::error; one that is of neither
// is what it was. `own`, this machine's trouble if it has any, takes the place of a server that
// hung up or took too long. Called from its handler.
[[noreturn]] void raise_as_web_error(const failure& below, std::optional<error> own = {});
// The same for a request that is not to be sent twice and may have reached a server: throws
// timed_out or maybe_done when the connection or this machine's memory failed, whoever is to
// blame, and nothing for another failure.
void raise_if_maybe_done(const failure& below);
// The error for the code with which http or the stream under it ended.
[[nodiscard]] error error_for(errc code) noexcept;

// The memory for the heads of one answer: also a server that sends one 1xx head after another
// gets no more of it. An alloc::allocator over default_heap.
class head_memory {
public:
  // 16 KiB of heads, each field counted with its entry, in blocks that may be half empty, and a
  // page: what is within that always fits, and what does not fit is over it.
  static constexpr std::size_t most = std::size_t{2} * 16384 + alloc::page_bytes;

  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (bytes > left_) {
      is_over = true;
      return nullptr;
    }
    void* const block = alloc::default_heap.allocate(bytes, align);
    if (block == nullptr)
      is_refused = true;
    else
      left_ -= bytes;
    return block;
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    alloc::default_heap.deallocate(block, bytes, align);
  }
  // From here on `most`, whatever was taken before.
  void limit() noexcept { *this = {}; }
  // The head is there: what follows, its trailers, has a limit of http's own.
  void lift() noexcept { left_ = static_cast<std::size_t>(-1); }

  bool is_over = false;    // the heads were too large
  bool is_refused = false; // the heap had nothing left

private:
  std::size_t left_ = most;
};

// One request, from its address to the end of its answer.
class open_answer {
public:
  using next_piece = task<std::optional<std::span<const std::byte>>>;
  // What differs with the network. A table and no virtual functions: Clang 20 can leave those of
  // a class template out of a program that calls a client from a generic lambda, which then does
  // not link.
  struct acts {
    next_piece (*piece)(open_answer&, io::cancel_token stop);
    void (*give_up)(open_answer&, error code) noexcept;
    void (*go)(open_answer&) noexcept;
  };

  open_answer(const acts& own, exec::executor& on, time::duration limit) noexcept
      : own_(&own), loop(&on), within(limit) {}
  open_answer(const open_answer&) = delete;
  open_answer& operator=(const open_answer&) = delete;

  // The next piece of the body, empty at its end or when `stop` came first. Throws: web::error.
  next_piece piece(io::cancel_token stop) { return own_->piece(*this, stop); }
  // Hangs up, so that every piece from here on throws `code`.
  void give_up(error code) noexcept { own_->give_up(*this, code); }
  // Ends it: closes what is open and gives back the memory, this object's too.
  void go() noexcept { own_->go(*this); }

  // The head as it came, whose texts are in `heads`: status, fields and what `reason()` says.
  // Throws: web::error (no_memory).
  void keep_head(const http::response_head& came);

private:
  const acts* own_;

public:
  exec::executor* loop;
  time::duration within; // the request's, for `text` again
  // The addresses, one behind the other as redirects come, and the texts of the request.
  alloc::standalone_arena words{alloc::default_heap};
  head_memory head_room;
  alloc::standalone_arena heads{head_room}; // the latest answer's head and trailers
  std::string_view address;                 // the one asked last, in `words`
  http::response_head head;
  std::string_view reason;     // in `heads`
  bool finished = false;       // the body was read to its end
  std::optional<error> broken; // why there is no more of it, though it has not ended
  kept_text text;              // all of it, once `text` was called

protected:
  ~open_answer() = default;
};

// The text of `one`, all that is left; empty when `stop` came first. Throws: web::error.
task<std::optional<std::string_view>> read_text(open_answer& one, std::size_t limit,
                                                io::cancel_token stop);

} // namespace vtr::web::detail

// The async frame header (decision 0107 items 1 to 3): the first base of every vtr
// promise, so the chain of coroutines awaiting a frame can be walked from it with nothing
// added at a throw or an await.
//
// Every promise type in vtr (`task`'s, `when_all`'s children, the detached starters',
// `web::handler_task`'s, `http2`'s stream runs') derives first from `async_frame`, which
// holds the continuation (the awaiting coroutine, or the no-op coroutine) and the stored
// exception. A vtr task may be awaited only from such a coroutine (`task`'s awaiter
// asserts it at compile time), so the continuation of every frame in a chain is itself an
// async frame. GCC and Clang lay a frame out as its resume and destroy function pointers,
// then the promise at the next multiple of its alignment. A promise aligned to at most two
// pointers (asserted, `is_async_frame_promise`) therefore sits right after them, where
// `std::coroutine_handle<async_frame>` expects its header: a frame address and its header
// convert both ways. The header is the promise's first non-empty base, at its offset 0
// (the Itanium C++ ABI's layout).
//
// A frame is named by its destroy function, the frame's second word (`frame_function`):
// GCC clears the resume word once the body ends in `unhandled_exception`, and Clang's
// elided frames carry their cleanup function there; each names the coroutine (with a
// clone suffix: `.destroy`, `.cleanup`). Elided frames keep their own header, so the
// chain is the same with and without elision.
//
// The boundary: every promise's `unhandled_exception` stores the exception into its
// header's `failure` through `vtr_coro_keep_exception(&failure)` (src/async_frame.cpp),
// out of line and shared. A program linked with throw-trace's capture wraps it (`--wrap`),
// and the wrap reaches the header from the member (`header_of`) and attaches the chain
// from it to the exception's record; any other program makes the same call to the plain
// function and pays nothing more.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <type_traits>

namespace vtr {

// The header at the start of every vtr promise (the header comment).
struct async_frame {
  // Resumed when the body finishes: the awaiting coroutine, set by its awaiter; the no-op
  // coroutine for a frame nothing awaits (a runner's, a detached starter's).
  std::coroutine_handle<> continuation = std::noop_coroutine();
  // The exception that ended the body, until the awaiter takes it (null otherwise).
  std::exception_ptr failure;
};

// Whether promise type `P` can sit in a chain: an async frame, aligned to at most two
// pointers (so its frame puts it where the header's handle expects it).
template <class P>
inline constexpr bool is_async_frame_promise =
    std::is_base_of_v<async_frame, P> && alignof(P) <= 2 * sizeof(void*);

// The header whose `failure` member is `*slot` (what vtr_coro_keep_exception is given).
inline async_frame* header_of(std::exception_ptr* slot) noexcept {
  static_assert(std::is_standard_layout_v<async_frame>);
  return reinterpret_cast<async_frame*>(reinterpret_cast<unsigned char*>(slot) -
                                        offsetof(async_frame, failure));
}

// The frame address of the coroutine whose promise starts with `frame`.
inline void* frame_address(async_frame& frame) noexcept {
  return std::coroutine_handle<async_frame>::from_promise(frame).address();
}

// The function that names the coroutine at frame address `address`: its destroy
// function's address (the header comment).
inline std::uintptr_t frame_function(const void* address) noexcept {
  std::uintptr_t words[2];
  std::memcpy(words, address, sizeof words);
  return words[1];
}

// Calls `visit(frame_function)` for `from` and each coroutine awaiting it, outward,
// until the no-op coroutine, a null continuation or `limit` frames; returns how many it
// visited, and sets `out_more` when the chain went on past `limit`.
template <class Visit>
std::size_t walk_awaiters(async_frame& from, std::size_t limit, Visit&& visit,
                          bool& out_more) noexcept {
  const void* const end = std::noop_coroutine().address();
  async_frame* at = &from;
  std::size_t count = 0;
  out_more = false;
  for (;;) {
    if (count == limit) {
      out_more = true;
      break;
    }
    visit(frame_function(frame_address(*at)));
    ++count;
    void* const next = at->continuation.address();
    if (next == nullptr || next == end)
      break;
    at = &std::coroutine_handle<async_frame>::from_address(next).promise();
  }
  return count;
}

} // namespace vtr

// Stores the exception being handled into `*slot`, the `failure` member of a coroutine's
// header; every vtr promise's `unhandled_exception` calls it with its own. Out of line,
// in coro's library, so throw-trace's capture can wrap it and reach the header from the
// member (header_of): a program without the capture makes the same one-argument call.
extern "C" void vtr_coro_keep_exception(std::exception_ptr* slot) noexcept;

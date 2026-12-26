// The async frame header (decision 0107 items 1 to 3): the first base of every vtr
// promise, so the chain of coroutines awaiting a frame can be walked from it with nothing
// added at a throw or an await.
//
// Every promise type in vtr (`task`'s, `web::handler_task`'s, `http2`'s stream runs') derives first
// from `async_frame`, which holds the continuation (the awaiting coroutine, or the no-op coroutine)
// and the stored exception. A vtr task may be awaited only from such a coroutine (`task`'s awaiter
// asserts it at compile time), so the continuation of every frame in a chain is itself an async
// frame, but for three promises with no header, which hold another word in the header's
// continuation place, so a program pays nothing for the chain in them. A detached starter
// (detached.hpp) holds the frame of the task it runs: a walk that reads a continuation leading back
// to where it came from stops there, ending the chain. A `when_all` child (when_all.hpp) holds its
// join's address plus `async_join_tag`: a walk that reads a tagged word takes the parent from the
// join (`async_join`) and goes on through it. A group child (dns's race children, `async_linked`)
// holds its group's address plus `async_end_tag`: the chain ends at the child, which nothing
// awaits. GCC and Clang lay a frame out as its resume and destroy function pointers, then the
// promise at the next multiple of its alignment. A promise aligned to at most two pointers
// (asserted, `is_async_frame_promise`) therefore sits right after them, where
// `std::coroutine_handle<async_frame>` expects its header: a frame address and its header convert
// both ways. The header is the promise's first non-empty base, at its offset 0 (the Itanium C++
// ABI's layout).
//
// A frame is named by its destroy function, the frame's second word (`frame_function`):
// GCC clears the resume word once the body ends in `unhandled_exception`, and Clang's
// elided frames carry their cleanup function there; each names the coroutine (with a
// clone suffix: `.destroy`, `.cleanup`). Elided frames keep their own header, so the
// chain is the same with and without elision.
//
// The boundary: every promise's `unhandled_exception` stores the exception into its header's
// `failure` through `vtr_coro_keep_exception(&failure)` (src/async_frame.cpp), out of line and
// shared. A program linked with throw-trace's capture wraps it (`--wrap`), and the wrap reaches the
// header from the member (`header_of`) and attaches the chain from it to the exception's record;
// any other program makes the same call to the plain function and pays nothing more. A group
// child's body stores what escapes it into its group's slot through `vtr_coro_store_exception`, the
// same function under a name the capture does not wrap: such a throw has no chain at the child, and
// gets one where the group's owner rethrows it (decision 0107 item 1).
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

// The front of a join's shared state (`when_all`'s), which its children's promises link
// to instead of carrying a header (the header comment).
struct async_join {
  std::size_t remaining;          // children not finished, plus one while starting them
  std::coroutine_handle<> parent; // the coroutine awaiting the join, resumed by the last child
};

// Added to a join's address in the link a join child's promise holds where a header's
// continuation would be: a frame address is at least pointer-aligned, so a set low bit
// tells the walk that the link names a join, whose parent comes next in the chain.
inline constexpr std::uintptr_t async_join_tag = 1;
static_assert(sizeof(std::coroutine_handle<>) == sizeof(std::uintptr_t),
              "the walk reads a continuation as the one word a frame address is");

// Added to a group's address in the link a group child's promise holds where a header's
// continuation would be (dns's race children, which their starter never awaits): a set
// second bit tells the walk that the chain ends at the child. A group is aligned to more
// than this tag, as a frame address is.
inline constexpr std::uintptr_t async_end_tag = 2;

// The first base of a promise with no header whose first word is a link the walk reads
// (a group child's, tagged async_end_tag): it may await a vtr task as an async frame does.
// Empty, so it adds nothing to the promise.
struct async_linked {};

// Whether promise type `P` can sit in a chain: an async frame (or a promise whose first
// word is a tagged link, async_linked), aligned to at most two pointers (so its frame puts
// it where the header's handle expects it).
template <class P>
inline constexpr bool is_async_frame_promise =
    (std::is_base_of_v<async_frame, P> || std::is_base_of_v<async_linked, P>) &&
    alignof(P) <= 2 * sizeof(void*);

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

// The frame of the coroutine that awaits `at`'s, or null where the chain ends. `came_from` is
// the frame that led to `at`'s, or null, and `end` the no-op coroutine's. On the way through
// a join, `through(join)` is called.
template <class Through>
[[gnu::always_inline]] inline void* awaiter_of(async_frame& at, const void* came_from,
                                               const void* end, Through&& through) noexcept {
  // The continuation's word, read as a word: a join child's promise holds a tagged link
  // to its join there instead (async_join_tag), a group child's one to its group, which
  // ends the chain (async_end_tag).
  std::uintptr_t link = 0;
  std::memcpy(&link, static_cast<const void*>(&at), sizeof link);
  if ((link & async_join_tag) != 0) {
    const auto* const join = reinterpret_cast<const async_join*>(link - async_join_tag);
    through(*join);
    link = reinterpret_cast<std::uintptr_t>(join->parent.address());
  } else if ((link & async_end_tag) != 0) {
    return nullptr;
  }
  void* const next = reinterpret_cast<void*>(link);
  if (next == nullptr || next == end || next == came_from)
    return nullptr;
#ifdef _MSC_VER
  // With Microsoft's library each source file has a no-op coroutine of its own, two words
  // long, whose resume and destroy functions are one. The linker can fold another's two
  // (/OPT:ICF) only where resuming does no more than free the frame, which no promise that
  // suspends at its end does, as every one of vtr's: the walk would end there, early.
  std::uintptr_t resume = 0;
  std::memcpy(&resume, next, sizeof resume);
  if (resume == frame_function(next))
    return nullptr;
#endif
  return next;
}

// Calls `visit(frame_function)` for `from` and each coroutine awaiting it, outward (from a
// `when_all` child to the join's parent), until the no-op coroutine, a null continuation, a
// continuation leading back to the frame the walk came from (a detached starter's: detached.hpp), a
// link tagged async_end_tag (a group child's) or `limit` frames; returns how many it visited, and
// sets `out_more` when the chain went on past `limit`.
template <class Visit>
std::size_t walk_awaiters(async_frame& from, std::size_t limit, Visit&& visit,
                          bool& out_more) noexcept {
  const void* const end = std::noop_coroutine().address();
  async_frame* at = &from;
  const void* came_from = nullptr;
  std::size_t count = 0;
  out_more = false;
  for (;;) {
    if (count == limit) {
      out_more = true;
      break;
    }
    void* const here = frame_address(*at);
    visit(frame_function(here));
    ++count;
    void* const next = awaiter_of(*at, came_from, end, [](const async_join&) {});
    if (next == nullptr)
      break;
    came_from = here;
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

// Stores the exception being handled into `*slot`, a slot outside any header (a group's),
// which the capture does not wrap: the same function as vtr_coro_keep_exception under a
// second name (src/async_frame.cpp), so a program pays nothing for it.
extern "C" void vtr_coro_store_exception(std::exception_ptr* slot) noexcept;

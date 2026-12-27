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
//
// The full tier (`VTR_ASYNC_FRAMES`, a build-wide option: cmake/vtr.cmake; decision 0107 items 4
// and 5). Each core knows the frame that runs on it (`detail::current_frame()`): a frame becomes
// current when it is resumed, keeping the one that was current in its `outer`, and gives the core
// back to that one when it suspends, so a frame that another resumes inline (an event's `set`) runs
// as the current one and the other is current again after. The promise's `await_transform` wraps
// every awaiter but a task's (`async_entering`), and the task's own awaiter, the initial suspend
// (`async_start`) and the final one (`async_stop`, or a final awaiter that leaves) do the same. A
// task's awaiter also keeps, in the awaited frame's `site`, the return address of a call in the
// awaiting coroutine's code (`vtr_async_await`, out of line), so the walk names where each frame
// waits: the line of its `co_await`. A promise without a header neither enters nor leaves, and a
// frame it awaits records no site. So a throw, a panic and `std::terminate` walk from the current
// frame (throw-trace). Off, none of it is compiled: the header is two words and no promise has an
// `await_transform`.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <type_traits>
#include <utility>
#if VTR_ASYNC_FRAMES && !__STDC_HOSTED__
#include <vtr/allocators/allocator.hpp> // VTR_ALLOC_MAX_CPUS
#endif

// Marks a coroutine return type whose immediately awaited calls may have their frames
// elided into the awaiting coroutine's (Clang's `coro_await_elidable`), and a parameter
// through which an awaited call passes such a call on (`coro_await_elidable_argument`).
// Empty where the compiler lacks them.
#if defined(__has_cpp_attribute) && __has_cpp_attribute(clang::coro_await_elidable) &&             \
    __has_cpp_attribute(clang::coro_await_elidable_argument)
#define VTR_CORO_AWAIT_ELIDABLE [[clang::coro_await_elidable]]
#define VTR_CORO_AWAIT_ELIDABLE_ARGUMENT [[clang::coro_await_elidable_argument]]
#else
#define VTR_CORO_AWAIT_ELIDABLE
#define VTR_CORO_AWAIT_ELIDABLE_ARGUMENT
#endif

namespace vtr {

#if VTR_ASYNC_FRAMES
struct async_frame;
namespace detail {
template <class Awaiter>
struct async_entering;
template <class A>
decltype(auto) awaiter_of(A&& awaited);
// Whether `A` keeps the frames itself, as a task's await does (task.hpp): passed through.
template <class A>
concept enters_async_frames = requires { std::remove_cvref_t<A>::enters_async_frames; };
// Whether `A`'s answer must not be dropped (its `await_resume` carries
// `[[gnu::warn_unused_result]]`, as sync's awaiters do): async_entering's own `await_resume`
// then carries it too, since an attribute does not pass through a wrapper's call.
template <class A>
concept warns_dropped_result = requires { std::remove_cvref_t<A>::warns_dropped_result; };
} // namespace detail
#endif

// The header at the start of every vtr promise (the header comment).
struct async_frame {
  // Resumed when the body finishes: the awaiting coroutine, set by its awaiter; the no-op
  // coroutine for a frame nothing awaits (a runner's, a detached starter's).
  std::coroutine_handle<> continuation = std::noop_coroutine();
  // The exception that ended the body, until the awaiter takes it (null otherwise).
  std::exception_ptr failure;
#if VTR_ASYNC_FRAMES
  // The frame current when this one was last resumed, current again when it suspends; null for
  // none. Written by async_enter, read by async_leave, both on the core it runs on.
  async_frame* outer = nullptr;
  // Where the coroutine awaiting this one waits: a return address in its code, recorded by a
  // task's awaiter (vtr_async_await); 0 when no awaiter with a header recorded one.
  std::uintptr_t site = 0;

  // A task (and anything that keeps the frames itself) is awaited as it is, so Clang still
  // places an awaited call's frame in this one's.
  template <detail::enters_async_frames A>
  A&& await_transform(VTR_CORO_AWAIT_ELIDABLE_ARGUMENT A&& awaited) noexcept {
    return std::forward<A>(awaited);
  }
  // Any other awaiter, wrapped so this frame leaves at its suspension and enters at its end.
  template <class A>
    requires(!detail::enters_async_frames<A>)
  auto await_transform(VTR_CORO_AWAIT_ELIDABLE_ARGUMENT A&& awaited) noexcept(
      noexcept(detail::awaiter_of(std::forward<A>(awaited))))
      -> detail::async_entering<decltype(detail::awaiter_of(std::forward<A>(awaited)))> {
    return {*this, detail::awaiter_of(std::forward<A>(awaited))};
  }
#endif
};

#if VTR_ASYNC_FRAMES
} // namespace vtr

// The frame running on each core (the header comment): a thread's own in a hosted program, a
// core's in an image. Defined in src/async_frame.cpp; read by throw-trace and the debugger.
#if __STDC_HOSTED__
extern "C" constinit thread_local vtr::async_frame* vtr_async_current;
#else
extern "C" constinit vtr::async_frame* vtr_async_current[VTR_ALLOC_MAX_CPUS];
#if VTR_ALLOC_MAX_CPUS > 1
extern "C" unsigned vtr_cpu_index() noexcept; // the platform's, as allocators/pool.hpp says
#endif
#endif

// Records in `*awaited` where `caller`, which awaits it, waits (its own return address, in the
// caller's code: called from a task awaiter's inlined await_suspend) and gives the core back to
// the frame that was current before `caller`. Out of line, so the address is the await's.
extern "C" void vtr_async_await(vtr::async_frame* caller, vtr::async_frame* awaited) noexcept;

namespace vtr::detail {

// This core's current frame (the header comment).
inline async_frame*& current_frame() noexcept {
#if __STDC_HOSTED__
  return vtr_async_current;
#elif VTR_ALLOC_MAX_CPUS == 1
  return vtr_async_current[0];
#else
  return vtr_async_current[vtr_cpu_index()];
#endif
}

// Makes `frame`, which has just been resumed, the current one, keeping the one before. Nothing when
// it is current already: an await that did not suspend.
inline void async_enter(async_frame& frame) noexcept {
  async_frame*& current = current_frame();
  if (current != &frame) {
    frame.outer = current;
    current = &frame;
  }
}
// The same for a frame that is known not to be current: one that starts (async_start), or a
// task's awaiter, which left when it awaited. No test of the current frame.
inline void async_enter_left(async_frame& frame) noexcept {
  async_frame*& current = current_frame();
  frame.outer = current;
  current = &frame;
}
// Gives the core back to the frame `frame` took it from: `frame` is about to suspend.
inline void async_leave(async_frame& frame) noexcept { current_frame() = frame.outer; }

// What `co_await` would take from `awaited`: its operator co_await's result, or itself.
template <class A>
decltype(auto) awaiter_of(A&& awaited) {
  if constexpr (requires { std::forward<A>(awaited).operator co_await(); })
    return std::forward<A>(awaited).operator co_await();
  else if constexpr (requires { operator co_await(std::forward<A>(awaited)); })
    return operator co_await(std::forward<A>(awaited));
  else
    return std::forward<A>(awaited);
}

// An awaiter (`Awaiter`: a reference to the awaited object, or what its operator co_await gave)
// around which the awaiting frame leaves and enters: what async_frame::await_transform returns.
template <class Awaiter>
struct async_entering {
  async_frame& frame; // the awaiting coroutine's header
  Awaiter inner;
  bool await_ready() noexcept(noexcept(inner.await_ready())) { return inner.await_ready(); }
  // Inline as the inner one is (coro_inline_awaits): a call of its own costs every await.
  template <class P>
  [[gnu::always_inline]] decltype(auto)
  await_suspend(std::coroutine_handle<P> self) noexcept(noexcept(inner.await_suspend(self))) {
    if constexpr (noexcept(inner.await_suspend(self))) {
      async_leave(frame);
      return inner.await_suspend(self);
    } else {
      // One that may throw runs with the frame still current, so a throw there walks from it
      // (and the coroutine, which then runs again, stays current); the core goes back after it
      // returns, to the frame read before: the inner one may resume the coroutine, which may
      // end, or another core may.
      async_frame* const outer = frame.outer;
      if constexpr (std::is_void_v<decltype(inner.await_suspend(self))>) {
        inner.await_suspend(self);
        current_frame() = outer;
      } else {
        auto suspended = inner.await_suspend(self);
        current_frame() = outer;
        return suspended;
      }
    }
  }
  decltype(auto) await_resume() noexcept(noexcept(inner.await_resume()))
    requires(!warns_dropped_result<Awaiter>)
  {
    async_enter(frame);
    return inner.await_resume();
  }
  // The same for an answer that must not be dropped (warns_dropped_result).
  [[gnu::warn_unused_result]] decltype(auto) await_resume() noexcept(noexcept(inner.await_resume()))
    requires warns_dropped_result<Awaiter>
  {
    async_enter(frame);
    return inner.await_resume();
  }
};

} // namespace vtr::detail

namespace vtr {

// A promise's initial suspend with the full tier: the frame enters when it starts.
struct async_start {
  async_frame& frame; // the promise's header
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<>) noexcept {}
  void await_resume() noexcept { detail::async_enter_left(frame); } // it has never run
};

// A promise's final suspend with the full tier, for one that suspends at its end and resumes
// nothing: the frame leaves.
struct async_stop {
  async_frame& frame; // the promise's header
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<>) noexcept { detail::async_leave(frame); }
  void await_resume() noexcept {}
};
#endif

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

// Calls `visit(frame_function)` for `from` and each coroutine awaiting it, outward (from a
// `when_all` child to the join's parent), until the no-op coroutine, a null continuation, a
// continuation leading back to the frame the walk came from (a detached starter's: detached.hpp), a
// link tagged async_end_tag (a group child's) or `limit` frames; returns how many it visited, and
// sets `out_more` when the chain went on past `limit`. With the full tier a coroutine whose
// await recorded a site is visited with the address just before it (inside the call it waits in),
// which names the line of its `co_await`, in place of its destroy function.
template <class Visit>
std::size_t walk_awaiters(async_frame& from, std::size_t limit, Visit&& visit,
                          bool& out_more) noexcept {
  const void* const end = std::noop_coroutine().address();
  async_frame* at = &from;
  const void* came_from = nullptr;
  std::size_t count = 0;
#if VTR_ASYNC_FRAMES
  std::uintptr_t site = 0; // where `at` waits, recorded in the frame the walk came from
#endif
  out_more = false;
  for (;;) {
    if (count == limit) {
      out_more = true;
      break;
    }
    void* const here = frame_address(*at);
#if VTR_ASYNC_FRAMES
    // An address inside the call that waits: exact, as a function's start is.
    visit(site != 0 ? site - 1 : frame_function(here));
#else
    visit(frame_function(here));
#endif
    ++count;
    // The continuation's word, read as a word: a join child's promise holds a tagged link
    // to its join there instead (async_join_tag), a group child's one to its group, which
    // ends the chain (async_end_tag).
    std::uintptr_t link = 0;
    std::memcpy(&link, static_cast<const void*>(at), sizeof link);
#if VTR_ASYNC_FRAMES
    // Only a header has a site; a promise whose first word is a tagged link has none.
    site = (link & (async_join_tag | async_end_tag)) == 0 ? at->site : 0;
#endif
    if ((link & async_join_tag) != 0) {
      const auto* const join = reinterpret_cast<const async_join*>(link - async_join_tag);
      link = reinterpret_cast<std::uintptr_t>(join->parent.address());
    } else if ((link & async_end_tag) != 0) {
      break;
    }
    void* const next = reinterpret_cast<void*>(link);
    if (next == nullptr || next == end || next == came_from)
      break;
#ifdef _MSC_VER
    // With Microsoft's library each source file has a no-op coroutine of its own, two words
    // long, whose resume and destroy functions are one. The linker can fold another's two
    // (/OPT:ICF) only where resuming does no more than free the frame, which no promise that
    // suspends at its end does, as every one of vtr's: the walk would end there, early.
    std::uintptr_t resume = 0;
    std::memcpy(&resume, next, sizeof resume);
    if (resume == frame_function(next))
      break;
#endif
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

// Coroutine handlers (decision 0102): a route whose handler awaits I/O before it answers
// returns a `web::handler_task<T>`, T being what a plain handler would return (text, a
// status, a web::result) or void (the handler wrote the response itself):
//
//   web::handler_task<std::string_view> now(clock_app& app, web::arena& arena,
//                                           io::cancel_token stop) {
//     auto answer = co_await app.upstream.fetch("/time", arena, stop);
//     co_return answer ? *answer : "no time\n";
//   }
//
// Its frame comes from the request's arena (the arena of its `web::arena&` or
// `const http::request&` parameter, one of which it must take: a compile error
// otherwise), so the connection's frame does not carry the largest handler's, and the
// frame is not elided into its awaiter: the type has no VTR_CORO_AWAIT_ELIDABLE. When the
// arena cannot hold the frame the handler is not run and the request is answered 500, a
// value. The frame is freed with the arena, when the request ends; destroying it frees
// nothing.
//
// The router (router.hpp) binds the parameters, builds the task, and returns an
// awaited_response, which the server awaits once (http's awaited handler kind): the task
// runs, its result is written to the response as a plain handler's is, and the response
// goes out only then. What the body lets escape is rethrown from that await to the
// server's handler boundary (decision 0096 item 19), which answers 500 before the head.
//
// Lifetimes: captures and queries are taken by value (a compile error otherwise), so they
// live in the frame; state objects, the request, the response and the arena handle outlive
// the task. Text a handler returns must outlive the frame: a view of state, of the request
// or of the arena, never of a local. A handler that calls take_arena() on its request
// gets a holder whose arena outlives the frame whatever the holder does: given back while
// the frame lives (a local of the handler, destroyed before its frame), the arena goes
// back when the request ends; kept past it (moved into state), when the holder gives it
// back (detail::frame_arena). A coroutine the handler
// awaits takes its frame as coro's rules say: a vtr::task awaited at once is elided into
// the handler's frame under Clang and comes from the default pool under GCC, unless it
// takes an allocator argument (the request's arena, say).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/allocators/arena_ref.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/http/server.hpp>
#include <vtr/web/detail/handler.hpp>

namespace vtr::web {

namespace detail {

// Whether a handler parameter of type A holds the request's arena.
template <class A>
inline constexpr bool holds_arena = std::same_as<std::remove_cvref_t<A>, alloc::arena_handle> ||
                                    std::same_as<std::remove_cvref_t<A>, http::request>;

// The request's arena from the first argument that holds it.
template <class First, class... Rest>
alloc::arena_ref arena_among(const First& first, const Rest&... rest) noexcept {
  if constexpr (std::same_as<std::remove_cvref_t<First>, alloc::arena_handle>)
    return first.ref();
  else if constexpr (std::same_as<std::remove_cvref_t<First>, http::request>)
    return first.arena();
  else
    return arena_among(rest...);
}

// The promise part every handler_task shares: lazy start, the frame from the request's
// arena, the awaiter resumed at the end, and the exception that ended the body. Its header
// (vtr/coro/async_frame.hpp) holds the continuation, the server's coroutine awaiting the
// response (set by awaited_response::await_suspend), and that exception, held only from
// the body's end to awaited_response's rethrow, with no suspension between.
struct handler_promise_base : async_frame {
  // The frame's alignment: what operator new without an alignment argument promises.
  static constexpr std::size_t frame_alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;

  // C++ passes the coroutine's arguments (the object first, for a member function): the
  // frame comes from the arena of the first that holds one. nullptr when the arena is
  // full: the call then returns an empty task (get_return_object_on_allocation_failure).
  // Both operators inlined into the coroutine, as coro's are (frame.hpp): GCC otherwise
  // pairs a class's operator new with its delete and warns that they do not match.
  template <class... Args>
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t size, const Args&... args) noexcept {
    static_assert((holds_arena<Args> || ...),
                  "web::handler_task: a coroutine handler takes web::arena& or const "
                  "http::request&, whose arena holds its frame");
    return arena_among(args...).allocate(size, frame_alignment);
  }
  // The arena frees the frame when the request ends.
  VTR_ALLOC_FORCE_INLINE static void operator delete(void* frame, std::size_t size) noexcept {
    (void)frame;
    (void)size;
  }

  std::suspend_always initial_suspend() noexcept { return {}; }
  // Resumes the awaiter by symmetric transfer.
  struct final_awaiter {
    bool await_ready() noexcept { return false; }
    template <class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
      return h.promise().continuation;
    }
    void await_resume() noexcept {}
  };
  final_awaiter final_suspend() noexcept { return {}; }
  void unhandled_exception() noexcept { vtr_coro_keep_exception(this, &failure); }
};

template <class T>
struct handler_promise;

// The request's arena while a coroutine handler that binds `const http::request&` runs
// from a frame in it, made in that arena by the router. The handler gets `inner`, the
// request with its arena held by `lent`, whose holder gives it back through this source:
// so a holder the handler takes (take_arena()) and gives back while its frame lives (a
// local of the handler, destroyed before final_suspend) keeps the arena. frame_ended(),
// after the frame is destroyed, returns the arena to the request it came from (the arena
// goes back when that request ends), unless the handler's holder still holds it, whose
// release then gives it back to its source. Never destroyed: the arena frees it.
struct frame_arena {
  using arena_type = alloc::owned_arena;
  // Takes `from`'s arena (empty when it has none); `from` must outlive the frame.
  explicit frame_arena(const http::request& from) noexcept
      : from_(&from), real_(from.take_arena()), inner(from.with_arena(lent_)) {}
  frame_arena(const frame_arena&) = delete;
  frame_arena& operator=(const frame_arena&) = delete;

  // An arena_source over `real_` only: it lends no other.
  arena_type* acquire() noexcept { return nullptr; }
  // A holder of `real_` gives it back: kept while the frame lives, else given back to its
  // source (from a local first: this object is in the arena it frees).
  void release(arena_type* arena) noexcept {
    if (running_) {
      given_back_ = true;
      return;
    }
    alloc::owned_arena last = std::move(*arena);
    last.release();
  }
  // The frame is destroyed (or was never made): the arena goes back to the request, unless
  // a holder the handler took still holds it.
  void frame_ended() noexcept {
    running_ = false;
    if (lent_ || given_back_)
      from_->return_arena(std::move(real_));
  }

private:
  const http::request* from_;              // where the arena came from and goes back to
  alloc::owned_arena real_;                // the request's arena, from `from_`
  alloc::owned_arena lent_{*this, &real_}; // `inner`'s, until the handler takes it

  bool running_ = true;     // frame_ended() not yet called
  bool given_back_ = false; // a holder released `real_` while running_

public:
  const http::request inner; // the request the handler binds
};

} // namespace detail

// A coroutine handler's result (the header comment): lazy, move-only, the frame owned
// until destroyed. Only the router starts and awaits it; it has no co_await of its own.
template <class T>
class [[nodiscard]] handler_task {
public:
  using promise_type = detail::handler_promise<T>;
  using handle_type = std::coroutine_handle<promise_type>;
  using value_type = T;

  handler_task() noexcept = default;
  explicit handler_task(handle_type frame) noexcept : h_(frame) {}
  handler_task(handler_task&& other) noexcept : h_(std::exchange(other.h_, {})) {}
  handler_task& operator=(handler_task&& other) noexcept {
    if (this != &other) {
      destroy();
      h_ = std::exchange(other.h_, {});
    }
    return *this;
  }
  ~handler_task() { destroy(); }

  // Whether it holds a frame: false when the arena could not hold one.
  [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(h_); }
  // Gives up the frame; the caller destroys it. For the router only.
  handle_type release() noexcept { return std::exchange(h_, {}); }

private:
  void destroy() noexcept {
    if (h_)
      h_.destroy();
    h_ = {};
  }
  handle_type h_{}; // the owned frame; null when empty or released
};

namespace detail {

template <class T>
struct handler_promise : handler_promise_base {
  handler_promise() noexcept {}
  ~handler_promise() {
    if (has_value)
      value.~T();
  }
  handler_task<T> get_return_object() noexcept {
    return handler_task<T>{std::coroutine_handle<handler_promise>::from_promise(*this)};
  }
  static handler_task<T> get_return_object_on_allocation_failure() noexcept { return {}; }
  template <class U>
    requires std::is_constructible_v<T, U&&>
  void return_value(U&& v) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
    ::new (static_cast<void*>(&value)) T(std::forward<U>(v));
    has_value = true;
  }
  union {
    T value; // constructed by return_value, destroyed with the promise
  };
  bool has_value = false; // whether `value` is constructed
};

template <>
struct handler_promise<void> : handler_promise_base {
  handler_task<void> get_return_object() noexcept {
    return handler_task<void>{std::coroutine_handle<handler_promise>::from_promise(*this)};
  }
  static handler_task<void> get_return_object_on_allocation_failure() noexcept { return {}; }
  void return_void() noexcept {}
};

} // namespace detail

// What router::operator() returns for a table with a coroutine route: the server awaits it
// once (http's awaited handler kind). Ready at once when the request went to a plain
// handler or was refused (the response is already written); otherwise it holds the chosen
// handler's frame and, awaited, runs it to the end, then writes its result to the
// response, or rethrows what it threw after recording its route for on_failure.
// Destroying it destroys the frame in whatever state (a connection torn down while the
// handler is suspended): the handler's locals are destroyed, and its awaited operations
// are abandoned as coro's tasks are. The request it was made for must outlive it.
class [[nodiscard]] awaited_response {
public:
  // Writes the result, or rethrows: typed by the handler's result.
  using finish_fn = void (*)(awaited_response&);

  awaited_response() noexcept = default;
  awaited_response(awaited_response&& other) noexcept
      : frame_(std::exchange(other.frame_, {})), promise_(other.promise_), finish_(other.finish_),
        rs_(other.rs_), arena_(std::exchange(other.arena_, nullptr)), current_(other.current_),
        route_(other.route_) {}
  awaited_response& operator=(awaited_response&&) = delete;
  awaited_response(const awaited_response&) = delete;
  awaited_response& operator=(const awaited_response&) = delete;
  // The frame first, then the arena it was in goes back (detail::frame_arena).
  ~awaited_response() {
    if (frame_)
      frame_.destroy();
    if (arena_ != nullptr)
      arena_->frame_ended();
  }

  // Takes a handler's frame (unstarted: await_suspend starts it), its promise, the finish
  // that reads it and writes to `rs`, and the request's arena kept for it (nullptr when the
  // handler does not bind the request, so cannot take the arena). Holds none before
  // (asserted). For the router only.
  void hold(std::coroutine_handle<> frame, detail::handler_promise_base& promise, finish_fn finish,
            http::response& rs, detail::frame_arena* kept) noexcept {
    VTR_ASSERT(!frame_);
    frame_ = frame;
    promise_ = &promise;
    finish_ = finish;
    rs_ = &rs;
    arena_ = kept;
  }
  // Where the router records the running route (`out_current`, written on a throw so that
  // on_failure names the route), and this one's index. For the router only.
  void record_route(std::uint16_t& out_current, std::uint16_t route) noexcept {
    current_ = &out_current;
    route_ = route;
  }

  [[nodiscard]] bool await_ready() const noexcept { return !frame_; }
  // The caller's promise starts with an async frame, so the chain from the handler goes on
  // through the server's coroutines.
  template <class P>
  std::coroutine_handle<> await_suspend(std::coroutine_handle<P> caller) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "web::awaited_response is awaited from a coroutine whose promise derives "
                  "first from vtr::async_frame (vtr/coro/async_frame.hpp)");
    promise_->continuation = caller;
    return frame_;
  }
  // Throws: what the handler let escape.
  void await_resume() {
    if (frame_)
      finish_(*this);
  }

  // For finish functions: the frame, the response, and the route on a throw.
  [[nodiscard]] std::coroutine_handle<> frame() const noexcept { return frame_; }
  [[nodiscard]] http::response& response() const noexcept { return *rs_; }
  void failed() const noexcept {
    if (current_ != nullptr)
      *current_ = route_;
  }

private:
  std::coroutine_handle<> frame_{};                 // the handler's, owned; null when ready
  detail::handler_promise_base* promise_ = nullptr; // its promise, for the continuation
  finish_fn finish_ = nullptr;
  http::response* rs_ = nullptr;
  detail::frame_arena* arena_ = nullptr; // the kept arena, ended after the frame; or none
  std::uint16_t* current_ = nullptr;     // the router's running route, set on a throw
  std::uint16_t route_ = 0;
};

} // namespace vtr::web

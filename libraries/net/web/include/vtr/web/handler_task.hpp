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
// value. The frame is freed with the arena, when the request ends (one that binds the
// request: in an arena apart, given back once the frame is destroyed, below); destroying
// it frees nothing.
//
// The router (router.hpp) binds the parameters, builds the task, and returns an
// awaited_response, which the server awaits once (http's awaited handler kind): the task
// runs, its result is written to the response as a plain handler's is, and the response
// goes out only then. What the body lets escape is rethrown from that await to the
// server's handler boundary (decision 0096 item 19), which answers 500 before the head.
//
// Lifetimes: captures and queries are taken by value (a compile error otherwise), so they
// live in the frame; state objects, the request, the response and the request's arena
// outlive the task. Text a handler returns must outlive the frame: a view of state, of
// the request or of the arena, never of a local. A handler that binds the request may
// take its arena (take_arena) into an arena of its own, a local or one in state: its
// frame is then in an arena apart, over the same memory, given back when the frame ends
// (detail::frame_arena), so what the handler does with the request's arena never frees
// the frame it runs in. The server reads nothing of the head after a take (on_failure
// gets an empty head); after a take into a local, text it returns views neither the
// request nor that local, both gone when it returns. A coroutine the handler awaits takes
// its frame as coro's rules say: a vtr::task awaited at once is elided into the handler's
// frame under Clang and comes from the default pool under GCC, unless it takes an
// allocator argument (the request's arena, say).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/http/server.hpp>
#include <vtr/web/detail/handler.hpp>

namespace vtr::web {

namespace detail {

// Whether a handler parameter of type A is the request, or the request's arena.
template <class A>
inline constexpr bool is_request = std::same_as<std::remove_cvref_t<A>, http::request>;
template <class A>
inline constexpr bool is_arena = std::same_as<std::remove_cvref_t<A>, alloc::arena>;
template <class A>
inline constexpr bool holds_arena = is_request<A> || is_arena<A>;

// The arena a handler's frame comes from: the arena of its request parameter when it has
// one (when the router keeps the frame in an arena apart, frame_arena below, that request
// is over it while the frame is made), else its web::arena& parameter.
template <class First, class... Rest>
alloc::arena& request_arena_among(First& first, Rest&... rest) noexcept {
  if constexpr (is_request<First>)
    return first.arena();
  else
    return request_arena_among(rest...);
}
template <class First, class... Rest>
alloc::arena& arena_among(First& first, Rest&... rest) noexcept {
  if constexpr (is_arena<First>)
    return first;
  else
    return arena_among(rest...);
}
template <class... Args>
alloc::arena& frame_arena_among(Args&... args) noexcept {
  if constexpr ((is_request<Args> || ...))
    return request_arena_among(args...);
  else
    return arena_among(args...);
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
  // frame comes from frame_arena_among's arena. nullptr when the arena refuses: the call
  // then returns an empty task (get_return_object_on_allocation_failure). Both operators
  // inlined into the coroutine, as coro's are (frame.hpp): GCC otherwise pairs a class's
  // operator new with its delete and warns that they do not match.
  template <class... Args>
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t size, Args&... args) noexcept {
    static_assert((holds_arena<Args> || ...),
                  "web::handler_task: a coroutine handler takes web::arena& or const "
                  "http::request&, whose arena holds its frame");
    return frame_arena_among(args...).allocate(size, frame_alignment);
  }
  // The arena frees the frame when the request ends.
  VTR_ALLOC_FORCE_INLINE static void operator delete(void* frame, std::size_t size) noexcept {
    (void)frame;
    (void)size;
  }

#if VTR_ASYNC_FRAMES
  async_start initial_suspend() noexcept { return {*this}; } // the frame enters: async_frame.hpp
#else
  std::suspend_always initial_suspend() noexcept { return {}; }
#endif
  // Resumes the awaiter by symmetric transfer.
  struct final_awaiter {
    bool await_ready() noexcept { return false; }
    template <class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
#if VTR_ASYNC_FRAMES
      vtr::detail::async_leave(h.promise());
#endif
      return h.promise().continuation;
    }
    void await_resume() noexcept {}
  };
  final_awaiter final_suspend() noexcept { return {}; }
  void unhandled_exception() noexcept { vtr_coro_keep_exception(&failure); }
};

template <class T>
struct handler_promise;

// The frame of a coroutine handler that binds `const http::request&`, in an arena of its
// own over the request arena's memory (`frame`, which holds this object too, made by
// make()): the handler may take the request's arena (take_arena) into a local, which
// gives it back before the frame ends, so the frame cannot live there. While the router
// calls the handler, the request it binds is inner() over `frame`, so the frame's
// operator new allocates there; handler_called() then makes it the request over its own
// arena again (the same object: the frame's reference stays valid), so what the handler
// allocates or takes is the request's. frame_ended(), after the frame is destroyed, gives
// `frame` back, this object with it. Never destroyed otherwise.
class frame_arena {
public:
  // A frame_arena in its own arena over `from`'s memory, or nullptr when that memory
  // refuses or `from`'s arena has none; `from` must outlive the frame.
  static frame_arena* make(const http::request& from) noexcept {
    alloc::arena_memory* memory = from.arena().memory();
    if (memory == nullptr)
      return nullptr;
    alloc::arena first(*memory);
    void* at = first.allocate(sizeof(frame_arena), alignof(frame_arena));
    if (at == nullptr)
      return nullptr;
    auto* made = ::new (at) frame_arena(from, *memory);
    made->frame_.adopt(first); // the arena now holds the block this object is in
    return made;
  }
  frame_arena(const frame_arena&) = delete;
  frame_arena& operator=(const frame_arena&) = delete;
  // The request the handler binds: over `frame` until handler_called(), then `from`'s.
  [[nodiscard]] const http::request& inner() const noexcept {
    return *std::launder(reinterpret_cast<const http::request*>(inner_));
  }
  // The arena the frame comes from.
  [[nodiscard]] alloc::arena& frame() noexcept { return frame_; }
  // The handler's frame is made: inner() is now `from` itself (a copy over its arena).
  void handler_called() noexcept { ::new (static_cast<void*>(inner_)) http::request(*from_); }
  // The frame is destroyed (or was never made): every block of `frame` goes back, the one
  // this object is in among them. Touches nothing after.
  void frame_ended() noexcept { frame_.release(); }

private:
  frame_arena(const http::request& from, alloc::arena_memory& memory) noexcept
      : frame_(memory), from_(&from) {
    ::new (static_cast<void*>(inner_)) http::request(from.with_arena(frame_));
  }
  static_assert(std::is_trivially_destructible_v<http::request>); // replaced, never destroyed

  alloc::arena frame_;        // holds this object and the frame
  const http::request* from_; // the request the handler is called for
  alignas(http::request) std::byte inner_[sizeof(http::request)]; // inner()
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
  // The caller is the server's connection coroutine, a vtr::task (an async frame, so the
  // chain from the handler goes on through it). Not checked at compile time: an awaiter
  // that wraps this one (web_host's request log) passes the handle on type-erased.
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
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

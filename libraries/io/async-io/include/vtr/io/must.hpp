// A request whose failure ends the task (decision 0265):
//
//   auto read = co_await io::must(disk.read_blocks(0, 1, std::move(buffer)));
//   use(read.buffer.bytes());
//   co_await io::must(disk.flush());
//
// A request throws its failures by itself, and returns a few codes as values: `canceled` and
// `no_buffer_space`, and a datagram socket some more (concepts.hpp). `must` throws those too, and
// so what comes back is there. A loop that receives keeps the plain await: a refused frame does
// not end it.
//
// It has no frame and allocates nothing. It refers to the request, so it is awaited in the
// expression that made it.
#pragma once

#include <concepts>
#include <coroutine>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

// What a request with a buffer gave: a completion that is known to be good.
template <class T>
struct finished {
  T value; // the bytes moved, or a datagram's datagram_info
  vtr::lease buffer;
};

namespace detail {

constexpr bool no_code_is_a_value(error) noexcept { return false; }

template <class T>
finished<T> insist(completion<T>&& done) {
  completion<T> good = raise_failures(std::move(done), &no_code_is_a_value);
  return {std::move(*good.status), std::move(good.buffer)};
}
template <class T>
T insist(outcome<T>&& done) {
  outcome<T> good = raise_failures(std::move(done), &no_code_is_a_value);
  if constexpr (!std::is_void_v<T>)
    return std::move(*good);
}

template <class Request>
concept has_co_await = requires(Request&& r) { std::forward<Request>(r).operator co_await(); };

// The awaiter of `request`: what its operator co_await gives, or itself.
template <class Request>
decltype(auto) awaiter_of(Request&& request) {
  if constexpr (has_co_await<Request>)
    return std::forward<Request>(request).operator co_await();
  else
    return std::forward<Request>(request);
}

template <class Awaiter> // a reference to the request, or the awaiter that it made
struct must_awaiter {
  Awaiter inner;
  bool await_ready() noexcept(noexcept(inner.await_ready())) { return inner.await_ready(); }
  decltype(auto)
  await_suspend(std::coroutine_handle<> waiter) noexcept(noexcept(inner.await_suspend(waiter))) {
    return inner.await_suspend(waiter);
  }
  auto await_resume() { return insist(inner.await_resume()); }
};

template <class Request>
class insisted {
public:
  explicit insisted(Request&& request) noexcept : request_(request) {}
  insisted(const insisted&) = delete;
  insisted& operator=(const insisted&) = delete;
  // Of a temporary only: one that was kept would refer to a request that is gone.
  auto operator co_await() && {
    return must_awaiter<decltype(awaiter_of(std::declval<Request>()))>{
        awaiter_of(std::move(request_))};
  }

private:
  Request& request_;
};

} // namespace detail

// What `request` gives: `finished<T>` for one that returns a completion<T>, T for one that returns
// an outcome<T>, nothing for an outcome<void>.
// Throws: what the request throws; for a code that it returns as a value the kind that
// raise_failure has for it, after its buffer went back: `state_conflict` for canceled,
// `out_of_space` for no_buffer_space, `connection_failure` for what ICMP says of a datagram.
template <class Request>
  requires(!std::is_reference_v<Request>)
[[nodiscard]] detail::insisted<Request> must(Request&& request) noexcept {
  return detail::insisted<Request>(std::forward<Request>(request));
}

} // namespace vtr::io

// The old form of a converted stream, listener, connect, datagram socket, source or block
// device, for a caller not yet converted to decision 0096 (until 13j's E9): every failure a value
// again, as before the object threw. Each adapter derives from the converted object, so everything
// else it offers (endpoints, options, a test double's controls) is reached as before.
//
// A failure the converted operation throws is caught at the adapter's `await_resume` and
// returned as its code (`vtr::failure::code()`). The operation's lease went back to its pool
// while the failure was thrown, so a failed read, write, receive or send comes back with an
// empty lease: the code is the same, but a caller that kept using the lease after a failure
// gets an empty one. A write after the shutdown is `closed` here, as the converted stream throws it
// (the form before reported invalid_argument). Holding the exception only inside the handler, each
// adapter takes one slot of the no-OS exception pool while one failure unwinds.
//
// The adapters are a conversion boundary of the transition (`.claude/rules/errors.md`,
// "Conversion boundaries"): they catch `vtr::failure` only, do nothing in the handler but
// record its code, and go with the last unconverted caller.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::io {

template <converted_stream S>
class legacy_stream;

namespace detail {

template <class A>
concept direct_awaiter = requires(A& a) {
  { a.await_ready() } -> std::convertible_to<bool>;
};

// What the old form of a converted result type `R` is: a stream outcome becomes an outcome
// of the stream's legacy_stream, anything else stays itself.
template <class R>
struct legacy_result {
  using type = R;
  static R from(R&& r) noexcept { return std::move(r); }
};
template <converted_stream S>
struct legacy_result<outcome<S>> {
  using type = result<legacy_stream<S>>;
  static type from(outcome<S>&& r) noexcept {
    if (!r)
      return std::unexpected(r.error());
    return legacy_stream<S>(std::move(*r));
  }
};

// The value the old form returns for a thrown code: the code, with an empty lease for an
// operation that owns one.
template <class R>
R legacy_failure(error code) noexcept {
  if constexpr (requires { R{std::unexpected(code), vtr::lease{}}; })
    return R{std::unexpected(code), vtr::lease{}};
  else
    return std::unexpected(code);
}

} // namespace detail

// An operation of a converted object in the old form: `A` is the converted operation, an
// awaiter or an awaitable whose `operator co_await() &&` gives one (a task). Awaiters are
// not movable, so it is made in place from `make` (make_legacy_op); awaited once, in place,
// as every operation.
template <class A>
class legacy_op {
  static decltype(auto) inner_of(A& op) noexcept {
    if constexpr (detail::direct_awaiter<A>)
      return (op);
    else
      return std::move(op).operator co_await();
  }
  using inner_type = std::remove_cvref_t<decltype(inner_of(std::declval<A&>()))>;
  using raw_result = decltype(std::declval<inner_type&>().await_resume());

public:
  using result_type = typename detail::legacy_result<raw_result>::type;

  // `make()` returns the operation (a prvalue, so it is built in place).
  template <class Make>
  legacy_op(std::in_place_t, Make make) : op_(make()) {}
  legacy_op(const legacy_op&) = delete;
  legacy_op& operator=(const legacy_op&) = delete;

  bool await_ready() noexcept {
    if constexpr (!detail::direct_awaiter<A>)
      awaiter_.emplace(inner_of(op_));
    return inner().await_ready();
  }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
    return inner().await_suspend(waiter);
  }
  // Throws: only what the converted operation throws that is not a `vtr::failure`
  // (`std::bad_alloc`).
  result_type await_resume() {
    error code{};
    try {
      return detail::legacy_result<raw_result>::from(inner().await_resume());
    } catch (const vtr::failure& f) {
      code = f.code();
    }
    return detail::legacy_failure<result_type>(code);
  }

private:
  inner_type& inner() noexcept {
    if constexpr (detail::direct_awaiter<A>)
      return op_;
    else
      return *awaiter_;
  }
  struct no_awaiter {};
  A op_;
  // The awaitable's awaiter, made when the operation is first awaited (a task's refers to
  // its frame, which op_ keeps).
  [[no_unique_address]] std::conditional_t<detail::direct_awaiter<A>, no_awaiter,
                                           std::optional<inner_type>> awaiter_{};
};

// The old form of the operation `make()` returns: `make_legacy_op([&] { return
// stream.read(std::move(l)); })`. Called at once; `make` may capture by reference.
template <class Make>
legacy_op<std::invoke_result_t<Make&>> make_legacy_op(Make make) {
  return {std::in_place, std::move(make)};
}

// `connect`'s old form, for a connect that is movable (a task: `co_await
// io::legacy_connect(uring::connect(ring, to))`) gives result<legacy_stream<S>>, a refused or
// failed connect as its code. An awaiter that cannot move goes through make_legacy_op.
template <std::move_constructible A>
legacy_op<A> legacy_connect(A op) {
  return make_legacy_op([&]() -> A { return std::move(op); });
}

// A converted stream in the old form: its read and writes return every code in the
// completion, and shutdown_write() an io::result<void>. Everything else is `S`'s.
template <converted_stream S>
class legacy_stream : public S {
public:
  legacy_stream() noexcept
    requires std::default_initializable<S>
  = default;
  // NOLINTNEXTLINE(google-explicit-constructor): a converted stream is taken as is
  legacy_stream(S&& stream) noexcept : S(std::move(stream)) {}

  auto read(vtr::lease buffer, cancel_token token = {}) {
    return make_legacy_op([&] { return S::read(std::move(buffer), token); });
  }
  auto write(vtr::lease buffer, cancel_token token = {}, write_option option = write_option::none) {
    return make_legacy_op([&] { return S::write(std::move(buffer), token, option); });
  }
  auto write_owned(vtr::lease buffer, cancel_token token = {},
                   write_option option = write_option::none)
    requires owned_write_stream<S>
  {
    return make_legacy_op([&] { return S::write_owned(std::move(buffer), token, option); });
  }
  auto write_gather(vtr::lease buffer, cancel_token token = {},
                    write_option option = write_option::none)
    requires gather_write_stream<S>
  {
    return make_legacy_op([&] { return S::write_gather(std::move(buffer), token, option); });
  }
  result<void> shutdown_write() {
    error code{};
    try {
      S::shutdown_write();
      return {};
    } catch (const vtr::failure& f) {
      code = f.code();
    }
    return std::unexpected(code);
  }
  // The converted stream, for a caller that is converted.
  S& converted() noexcept { return *this; }
};

// A converted listener in the old form: accept gives result<legacy_stream<...>>, its
// failures as codes.
template <stream_listener L>
class legacy_listener : public L {
public:
  using stream_type = legacy_stream<typename L::stream_type>;
  legacy_listener() noexcept
    requires std::default_initializable<L>
  = default;
  // NOLINTNEXTLINE(google-explicit-constructor): a converted listener is taken as is
  legacy_listener(L&& listener) noexcept : L(std::move(listener)) {}
  auto accept(cancel_token token = {}) {
    return make_legacy_op([&] { return L::accept(token); });
  }
};

// A source of connections (`dns::stream_source`) in the old form.
template <class Src>
class legacy_stream_source : public Src {
public:
  using stream_type = legacy_stream<typename Src::stream_type>;
  legacy_stream_source() = default;
  explicit legacy_stream_source(Src source) noexcept : Src(std::move(source)) {}
  auto connect(typename Src::endpoint_type to, cancel_token token) {
    return make_legacy_op([&] { return Src::connect(to, token); });
  }
  // Src's connect with a watch of what it waits on, where Src takes one (netstack's
  // tcp_stream_source: net::tcp_watch).
  template <class Watch>
  auto connect(typename Src::endpoint_type to, cancel_token token, Watch& watch)
    requires requires(Src& source) { source.connect(to, token, watch); }
  {
    return make_legacy_op([&] { return Src::connect(to, token, watch); });
  }
};

// A converted datagram socket in the old form: receive_from and send_to return every code
// in the completion (the ICMP-derived values, which the converted socket returns too,
// unchanged). Everything else is `S`'s; its bind goes through legacy_open.
template <datagram_socket S>
class legacy_datagram_socket : public S {
public:
  legacy_datagram_socket() noexcept
    requires std::default_initializable<S>
  = default;
  // NOLINTNEXTLINE(google-explicit-constructor): a converted socket is taken as is
  legacy_datagram_socket(S&& socket) noexcept : S(std::move(socket)) {}
  auto receive_from(vtr::lease buffer, cancel_token token = {}) {
    return make_legacy_op([&] { return S::receive_from(std::move(buffer), token); });
  }
  auto send_to(vtr::lease buffer, typename S::endpoint_type to, cancel_token token = {}) {
    return make_legacy_op([&] { return S::send_to(std::move(buffer), to, token); });
  }
  // S's send_from (an explicit IP source), where it has one, in the old form.
  template <class Address>
  auto send_from(vtr::lease buffer, Address source, typename S::endpoint_type to,
                 cancel_token token = {})
    requires requires(S& socket, vtr::lease l) { socket.send_from(std::move(l), source, to); }
  {
    return make_legacy_op([&] { return S::send_from(std::move(buffer), source, to, token); });
  }
  // S's set_ttl, where it has one, in the old form: a failure is its code, not a throw.
  // Throws: only what S::set_ttl throws that is not a `vtr::failure`.
  result<void> set_ttl(std::uint8_t ttl)
    requires requires(S& socket, std::uint8_t hops) { socket.set_ttl(hops); }
  {
    error code{};
    try {
      S::set_ttl(ttl);
      return {};
    } catch (const vtr::failure& f) {
      code = f.code();
    }
    return std::unexpected(code);
  }
  // The converted socket, for a caller that is converted.
  S& converted() noexcept { return *this; }
};

// A source of fresh datagram sockets (`dns::socket_source`) in the old form: open() gives
// result<legacy_datagram_socket<...>>, a failure to bind as its code.
template <class Src>
class legacy_socket_source : public Src {
public:
  using socket_type = legacy_datagram_socket<typename Src::socket_type>;
  legacy_socket_source() = default;
  explicit legacy_socket_source(Src source) noexcept : Src(std::move(source)) {}
  // Throws: only what Src::open throws that is not a `vtr::failure`.
  result<socket_type> open();
};

namespace detail {
// The old form of an object that opening (listen, bind) returns.
template <class T>
struct legacy_of {
  using type = T;
};
template <stream_listener L>
struct legacy_of<L> {
  using type = legacy_listener<L>;
};
template <datagram_socket D>
struct legacy_of<D> {
  using type = legacy_datagram_socket<D>;
};
} // namespace detail

// Opening (listen, bind) in the old form: `open` returns the converted object or throws;
// this returns it in the old form, or the code it threw.
// Throws: only what `open` throws that is not a `vtr::failure`.
template <class F>
auto legacy_open(F open) {
  using legacy = typename detail::legacy_of<std::remove_cvref_t<decltype(open())>>::type;
  error code{};
  try {
    return result<legacy>(legacy(open()));
  } catch (const vtr::failure& f) {
    code = f.code();
  }
  return result<legacy>(std::unexpected(code));
}

template <class Src>
result<typename legacy_socket_source<Src>::socket_type> legacy_socket_source<Src>::open() {
  return legacy_open([&] { return Src::open(); });
}

// A block device's read or write in the old form (legacy_block_device): legacy_op's
// completion, and a borrowed lease (lease::borrow: no release function) back as it went
// in when the converted operation threw, where legacy_op gives an empty one. A borrowed
// lease's storage is the caller's, so it is still there; a pooled lease went back to its
// pool while the failure was thrown and comes back empty.
template <class A>
class legacy_block_op {
public:
  template <class Make>
  legacy_block_op(std::in_place_t, const vtr::lease::raw& lent, std::uint32_t offset,
                  std::uint32_t size, Make make)
      : borrowed_(lent.release == nullptr ? lent.storage : nullptr), capacity_(lent.capacity),
        offset_(offset), size_(size), op_(std::in_place, std::move(make)) {}
  legacy_block_op(const legacy_block_op&) = delete;
  legacy_block_op& operator=(const legacy_block_op&) = delete;

  bool await_ready() noexcept { return op_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
    return op_.await_suspend(waiter);
  }
  // Throws: only what the converted operation throws that is not a `vtr::failure`.
  completion<std::size_t> await_resume() {
    completion<std::size_t> done = op_.await_resume();
    if (!done.status && done.buffer.empty() && borrowed_ != nullptr) {
      done.buffer = vtr::lease::borrow({borrowed_, capacity_});
      done.buffer.set_region(offset_, size_);
    }
    return done;
  }

private:
  std::byte* borrowed_; // the storage of a borrowed lease, else nullptr
  std::uint32_t capacity_, offset_, size_;
  legacy_op<A> op_;
};

// The old form of the block operation that `make()` returns, as make_legacy_op. It notes what
// `buffer` is (its storage, whether borrowed, its region) before `make` takes it.
template <class Make>
legacy_block_op<std::invoke_result_t<Make&>> make_legacy_block_op(vtr::lease& buffer, Make make) {
  const std::uint32_t offset = buffer.offset(), size = buffer.size();
  const vtr::lease::raw lent = buffer.detach();
  buffer = vtr::lease(lent.storage, lent.capacity, lent.release, lent.ctx);
  if (!buffer.empty())
    buffer.set_region(offset, size);
  return {std::in_place, lent, offset, size, std::move(make)};
}

// A converted block device in the old form (until 13j's E9 converts fat, exfat and
// partition): read_blocks and write_blocks return every code in the completion, flush()
// in its outcome. Built in place with `D`'s own constructors (drivers do not move), or
// from a converted device that moves (uring::block_file). Everything else is `D`'s: its
// opening (init, open), faults and statistics are reached as before, and converted()
// gives the converted device itself, for a contract suite or a converted caller.
template <block_device D>
class legacy_block_device : public D {
public:
  using D::D;
  legacy_block_device() noexcept(std::is_nothrow_default_constructible_v<D>)
    requires std::default_initializable<D>
  = default;
  // NOLINTNEXTLINE(google-explicit-constructor): a converted device is taken as is
  legacy_block_device(D&& device) noexcept
    requires std::move_constructible<D>
      : D(std::move(device)) {}

  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   cancel_token token = {}) {
    return make_legacy_block_op(
        buffer, [&] { return D::read_blocks(lba, count, std::move(buffer), token); });
  }
  auto write_blocks(std::uint64_t lba, vtr::lease buffer, cancel_token token = {},
                    block_write option = block_write::none) {
    return make_legacy_block_op(
        buffer, [&] { return D::write_blocks(lba, std::move(buffer), token, option); });
  }
  auto flush(cancel_token token = {}) {
    return make_legacy_op([&] { return D::flush(token); });
  }
  // The converted device, for a caller that is converted.
  D& converted() noexcept { return *this; }
};

} // namespace vtr::io

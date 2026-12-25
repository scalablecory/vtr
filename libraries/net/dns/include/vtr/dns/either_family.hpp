// Sockets for a machine that may be without IPv6, as many containers are. A dual-stack socket
// serves both families, but there it cannot be opened, not even to reach an IPv4 server. So:
//
//   either_family_sockets<Six, Four>  one source of datagram sockets out of two: the IPv6 one
//                                     where the machine has it, else the IPv4 one
//   either_family_streams<Six, Four>  one source of TCP connections out of two: the IPv4 one for
//                                     an IPv4 address, the IPv6 one for the others
//
// Both speak io::ipv6_endpoint, with IPv4 addresses mapped (::ffff:a.b.c.d), as a dual-stack
// socket does. They are a socket_source and a stream_source where `Six` and `Four` are. The
// streams are for dns::connector too: a program whose own are IPv6 alone finds a name there, and
// connects to nothing.
//
// An operation costs a branch, and nothing is allocated.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>

namespace vtr::dns {

namespace detail {

// An operation and its awaiter: the operation itself, or what a task's co_await makes of it,
// which is made here too, before the task begins.
template <class Op>
struct awaited_op {
  using awaiter = Op;
  template <class Make>
  explicit awaited_op(Make make) : wait(make()) {}
  awaiter wait;
};
template <class Op>
  requires requires(Op op) { std::move(op).operator co_await(); }
struct awaited_op<Op> {
  using awaiter = decltype(std::declval<Op>().operator co_await());
  template <class Make>
  explicit awaited_op(Make make) : op(make()), wait(std::move(op).operator co_await()) {}
  Op op;
  awaiter wait;
};

// What `Op` gives when it is awaited.
template <class Op>
using awaited = decltype(std::declval<typename awaited_op<Op>::awaiter&>().await_resume());
template <class Op>
using suspended = decltype(std::declval<typename awaited_op<Op>::awaiter&>().await_suspend({}));

// One of two operations, made in place, as awaiters do not move; or neither, and then the
// answer is there. `R` is made of either one's result by `Join`, a function object.
template <class R, class A, class B, class Join>
class either_op {
  static_assert(std::is_same_v<suspended<A>, suspended<B>>);

public:
  template <class Make>
  either_op(std::in_place_index_t<0> /*which*/, Make make) : which_(which::a) {
    ::new (static_cast<void*>(&a_)) awaited_op<A>(make);
  }
  template <class Make>
  either_op(std::in_place_index_t<1> /*which*/, Make make) : which_(which::b) {
    ::new (static_cast<void*>(&b_)) awaited_op<B>(make);
  }
  explicit either_op(R answer) noexcept : answer_(std::move(answer)) {}
  either_op(const either_op&) = delete;
  either_op& operator=(const either_op&) = delete;
  ~either_op() {
    if (which_ == which::a)
      a_.~awaited_op<A>();
    else if (which_ == which::b)
      b_.~awaited_op<B>();
  }

  bool await_ready() noexcept {
    return which_ == which::none ||
           (which_ == which::a ? a_.wait.await_ready() : b_.wait.await_ready());
  }
  suspended<A> await_suspend(std::coroutine_handle<> waiter) noexcept {
    return which_ == which::a ? a_.wait.await_suspend(waiter) : b_.wait.await_suspend(waiter);
  }
  // Throws: what the operation does.
  R await_resume() {
    if (which_ == which::none)
      return std::move(*answer_);
    return which_ == which::a ? Join{}(a_.wait.await_resume()) : Join{}(b_.wait.await_resume());
  }

private:
  enum class which : std::uint8_t { none, a, b };
  union {
    awaited_op<A> a_;
    awaited_op<B> b_;
  };
  std::optional<R> answer_; // with `none`
  which which_ = which::none;
};

// A result as it is, or an IPv4 datagram's with its addresses mapped.
struct as_ipv6 {
  template <class R>
  R operator()(R&& result) const noexcept {
    return std::move(result);
  }
  io::completion<io::datagram_info<io::ipv6_endpoint>>
  operator()(io::completion<io::datagram_info<io::ipv4_endpoint>>&& got) const noexcept {
    if (!got.status)
      return {std::unexpected(got.status.error()), std::move(got.buffer)};
    const auto& four = *got.status;
    return {io::datagram_info<io::ipv6_endpoint>{
                .size = four.size,
                .source = io::ipv6_endpoint(four.source),
                .destination = four.destination.is_any()
                                   ? io::ipv6_address{}
                                   : io::ipv6_address::mapped(four.destination),
                .truncated = four.truncated},
            std::move(got.buffer)};
  }
};

inline io::ipv4_endpoint as_ipv4(const io::ipv6_endpoint& mapped) noexcept {
  return {mapped.address().v4(), mapped.port()};
}

} // namespace detail

// A datagram socket that is one of two. Not moved while an operation is under way, as neither
// of them is.
template <io::datagram_socket Six, io::datagram_socket Four>
class either_family_socket {
  template <class R, class A, class B>
  using op = detail::either_op<R, A, B, detail::as_ipv6>;
  using receive_six = decltype(std::declval<Six&>().receive_from(vtr::lease{}, io::cancel_token{}));
  using receive_four =
      decltype(std::declval<Four&>().receive_from(vtr::lease{}, io::cancel_token{}));
  using send_six = decltype(std::declval<Six&>().send_to(vtr::lease{}, io::ipv6_endpoint{},
                                                         io::cancel_token{}));
  using send_four = decltype(std::declval<Four&>().send_to(vtr::lease{}, io::ipv4_endpoint{},
                                                           io::cancel_token{}));

public:
  using endpoint_type = io::ipv6_endpoint;
  // NOLINTNEXTLINE(google-explicit-constructor): either socket is one of these
  either_family_socket(Six socket) noexcept : socket_(std::in_place_index<0>, std::move(socket)) {}
  // NOLINTNEXTLINE(google-explicit-constructor)
  either_family_socket(Four socket) noexcept
      : socket_(std::in_place_index<1>, std::move(socket)) {}

  op<detail::awaited<receive_six>, receive_six, receive_four>
  receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
    if (Six* six = std::get_if<0>(&socket_))
      return {std::in_place_index<0>, [&] { return six->receive_from(std::move(buffer), stop); }};
    return {std::in_place_index<1>, [&] {
              return std::get_if<1>(&socket_)->receive_from(std::move(buffer), stop);
            }};
  }
  // From an IPv4 socket to an address that is not IPv4: network_unreachable, with the buffer.
  op<io::completion<std::size_t>, send_six, send_four>
  send_to(vtr::lease buffer, const io::ipv6_endpoint& to, io::cancel_token stop = {}) {
    if (Six* six = std::get_if<0>(&socket_))
      return {std::in_place_index<0>, [&] { return six->send_to(std::move(buffer), to, stop); }};
    if (!to.is_v4())
      return op<io::completion<std::size_t>, send_six, send_four>(io::completion<std::size_t>{
          std::unexpected(io::error::network_unreachable), std::move(buffer)});
    return {std::in_place_index<1>, [&] {
              return std::get_if<1>(&socket_)->send_to(std::move(buffer), detail::as_ipv4(to),
                                                       stop);
            }};
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    return std::visit([](const auto& each) { return io::ipv6_endpoint(each.local_endpoint()); },
                      socket_);
  }

private:
  std::variant<Six, Four> socket_;
};

// Datagram sockets of one family, which it finds out when it is made.
template <class Six, class Four>
class either_family_sockets {
public:
  using socket_type = either_family_socket<typename Six::socket_type, typename Four::socket_type>;

  // Opens an IPv6 socket and closes it. A failure means that there is no IPv6 here, and an IPv4
  // socket is tried, unless descriptors or memory are short. `failure()` says when neither
  // could be opened.
  either_family_sockets(Six six, Four four) : six_(std::move(six)), four_(std::move(four)) {
    const auto tried = six_.open();
    has_ipv6_ = tried.has_value();
    if (has_ipv6_)
      return;
    failure_ = tried.error();
    if (*failure_ == io::error::no_descriptors || *failure_ == io::error::no_buffer_space)
      return;
    if (const auto other = four_.open(); other)
      failure_.reset();
    else
      failure_ = other.error();
  }

  // Whether the sockets are IPv6 ones, which reach both families. It stays as it was found.
  [[nodiscard]] bool has_ipv6() const noexcept { return has_ipv6_; }
  // Why no socket could be opened when this was made; null when one could.
  [[nodiscard]] std::optional<io::error> failure() const noexcept { return failure_; }
  // Whether a socket of these can send to `to`.
  [[nodiscard]] bool reaches(const io::ipv6_endpoint& to) const noexcept {
    return has_ipv6_ || to.is_v4();
  }

  io::result<socket_type> open() {
    if (has_ipv6_) {
      auto made = six_.open();
      if (!made)
        return std::unexpected(made.error());
      return socket_type(std::move(*made));
    }
    auto made = four_.open();
    if (!made)
      return std::unexpected(made.error());
    return socket_type(std::move(*made));
  }

private:
  Six six_;
  Four four_;
  bool has_ipv6_ = false;
  std::optional<io::error> failure_;
};

// A TCP connection that is one of two.
template <io::byte_stream Six, io::byte_stream Four>
class either_family_stream {
  template <class A, class B>
  using op = detail::either_op<io::completion<std::size_t>, A, B, detail::as_ipv6>;
  using read_six = decltype(std::declval<Six&>().read(vtr::lease{}, io::cancel_token{}));
  using read_four = decltype(std::declval<Four&>().read(vtr::lease{}, io::cancel_token{}));
  using write_six = decltype(std::declval<Six&>().write(vtr::lease{}, io::cancel_token{},
                                                        io::write_option::none));
  using write_four = decltype(std::declval<Four&>().write(vtr::lease{}, io::cancel_token{},
                                                          io::write_option::none));

public:
  // NOLINTNEXTLINE(google-explicit-constructor): either stream is one of these
  either_family_stream(Six stream) noexcept : stream_(std::in_place_index<0>, std::move(stream)) {}
  // NOLINTNEXTLINE(google-explicit-constructor)
  either_family_stream(Four stream) noexcept
      : stream_(std::in_place_index<1>, std::move(stream)) {}

  op<read_six, read_four> read(vtr::lease buffer, io::cancel_token stop = {}) {
    if (Six* six = std::get_if<0>(&stream_))
      return {std::in_place_index<0>, [&] { return six->read(std::move(buffer), stop); }};
    return {std::in_place_index<1>,
            [&] { return std::get_if<1>(&stream_)->read(std::move(buffer), stop); }};
  }
  op<write_six, write_four> write(vtr::lease buffer, io::cancel_token stop = {},
                                  io::write_option option = io::write_option::none) {
    if (Six* six = std::get_if<0>(&stream_))
      return {std::in_place_index<0>, [&] { return six->write(std::move(buffer), stop, option); }};
    return {std::in_place_index<1>,
            [&] { return std::get_if<1>(&stream_)->write(std::move(buffer), stop, option); }};
  }
  auto shutdown_write() {
    return std::visit([](auto& each) { return each.shutdown_write(); }, stream_);
  }
  void close() noexcept {
    std::visit([](auto& each) { each.close(); }, stream_);
  }

private:
  std::variant<Six, Four> stream_;
};

// TCP connections, each by the family of the address that it goes to.
template <class Six, class Four>
class either_family_streams {
public:
  using stream_type = either_family_stream<typename Six::stream_type, typename Four::stream_type>;
  using endpoint_type = io::ipv6_endpoint;

private:
  struct as_either {
    template <class R>
    io::result<stream_type> operator()(R&& made) const noexcept {
      if (!made)
        return std::unexpected(made.error());
      return stream_type(std::move(*made));
    }
  };
  using connect_six = decltype(std::declval<Six&>().connect(io::ipv6_endpoint{}, {}));
  using connect_four = decltype(std::declval<Four&>().connect(io::ipv4_endpoint{}, {}));

public:
  either_family_streams(Six six, Four four) : six_(std::move(six)), four_(std::move(four)) {}

  detail::either_op<io::result<stream_type>, connect_six, connect_four, as_either>
  connect(const io::ipv6_endpoint& to, io::cancel_token stop) {
    if (!to.is_v4())
      return {std::in_place_index<0>, [&] { return six_.connect(to, stop); }};
    return {std::in_place_index<1>, [&] { return four_.connect(detail::as_ipv4(to), stop); }};
  }

private:
  Six six_;
  Four four_;
};

} // namespace vtr::dns

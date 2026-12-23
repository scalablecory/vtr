// Contract suite for the listener queue of a `stream_listener` (the native stack's
// `net::tcp_listener`, io_uring's `uring::tcp_listener` and `uring::multishot_listener`):
// connections that arrive while no accept waits are kept, and accepts take them in the order
// they arrived; an accept whose token is canceled ends `canceled` and loses no connection.
//
// Fixture requirements:
//   typename F::source_type;          // connect(endpoint, token) -> awaitable result<stream>
//   source_type& source();
//   listener_type& listener();        // the stream_listener under test
//   endpoint_type listener_endpoint();// its address, as the source names it
//   vtr::lease buffer();              // fresh, capacity >= 2048
//   awaitable settle();               // lets the connections made reach the listener's
//                                     // queue (the simulator's time, the kernel's completions)
//   bool run(vtr::task<void>);
#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace listener_cases {

// Writes the one byte `value` on `stream`; true when it went.
template <class F, class Stream>
vtr::task<bool> send_byte(F& fixture, Stream& stream, std::uint8_t value) {
  auto out = fixture.buffer();
  out.append(1)[0] = std::byte{value};
  auto w = co_await stream.write(std::move(out), cancel_token{}, write_option::flush);
  co_return w.status && *w.status == 1;
}

// After one connection is accepted (a listener that takes connections ahead of its accepts,
// as a multishot one, is then taking them), two connections made, each with a byte sent,
// while no accept waits: both are kept, and the accepts take them in the order they
// arrived.
template <class F>
vtr::task<void> queued_in_order(F& fixture, report& out) {
  auto opening = co_await fixture.source().connect(fixture.listener_endpoint(), cancel_token{});
  VTR_CONTRACT(out, opening.has_value());
  auto opened = co_await fixture.listener().accept();
  VTR_CONTRACT(out, opened.has_value());
  auto first = co_await fixture.source().connect(fixture.listener_endpoint(), cancel_token{});
  VTR_CONTRACT(out, first.has_value());
  const bool first_sent = co_await send_byte(fixture, *first, 1);
  VTR_CONTRACT(out, first_sent);
  auto second = co_await fixture.source().connect(fixture.listener_endpoint(), cancel_token{});
  VTR_CONTRACT(out, second.has_value());
  const bool second_sent = co_await send_byte(fixture, *second, 2);
  VTR_CONTRACT(out, second_sent);
  co_await fixture.settle();
  for (const std::uint8_t expected : {std::uint8_t{1}, std::uint8_t{2}}) {
    auto accepted = co_await fixture.listener().accept();
    VTR_CONTRACT(out, accepted.has_value());
    auto in = co_await accepted->read(fixture.buffer());
    VTR_CONTRACT(out, in.status && *in.status == 1);
    VTR_CONTRACT(out, in.buffer.bytes()[0] == std::byte{expected});
  }
}

// An accept whose token is already canceled ends `canceled`; the next connection is still
// accepted.
template <class F>
vtr::task<void> cancels(F& fixture, report& out) {
  cancel_source src;
  src.request_cancel();
  auto none = co_await fixture.listener().accept(src.token());
  VTR_CONTRACT(out, !none.has_value());
  VTR_CONTRACT(out, none.error() == error::canceled);
  auto client = co_await fixture.source().connect(fixture.listener_endpoint(), cancel_token{});
  VTR_CONTRACT(out, client.has_value());
  const bool sent = co_await send_byte(fixture, *client, 3);
  VTR_CONTRACT(out, sent);
  auto accepted = co_await fixture.listener().accept();
  VTR_CONTRACT(out, accepted.has_value());
  auto in = co_await accepted->read(fixture.buffer());
  VTR_CONTRACT(out, in.status && *in.status == 1 && in.buffer.bytes()[0] == std::byte{3});
}

} // namespace listener_cases

inline constexpr const char* listener_case_names[] = {"queued_in_order", "cancels"};

// Runs the listener contract case `name` over `fixture`.
template <class F>
report run_listener_case(F& fixture, std::string_view name) {
  using namespace listener_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {{"queued_in_order", &queued_in_order<F>}, {"cancels", &cancels<F>}};
  static_assert(std::size(cases) == std::size(listener_case_names));
  report out;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    out.suite_case = c.name;
    if (!fixture.run(c.fn(fixture, out)))
      out.expr = "did not complete (stall or timeout)";
    return out;
  }
  out.suite_case = "unknown case";
  out.expr = "no listener contract case of that name";
  return out;
}

} // namespace vtr::io::testing

// Contract suite for sources of TCP connections (`dns::stream_source`: the native stack's
// `net::tcp_stream_source`, io_uring's `uring::tcp_stream_source`). `connect(to, token)`
// gives a byte stream to a listening peer, connection_refused from a port nobody listens
// on, and `canceled` with a canceled token. A fixture whose source is converted (decision
// 0096: the refusal throws) declares `static constexpr bool throws_failures = true`.
//
// Fixture requirements:
//   typename F::source_type;          // connect(endpoint, token) -> awaitable result<stream>
//   source_type& source();
//   listener_type& listener();        // a stream_listener the source's streams reach
//   endpoint_type listener_endpoint();// its address, as the source names it
//   endpoint_type closed_endpoint();  // a port on the peer nobody listens on
//   vtr::lease buffer();              // fresh, capacity >= 2048
//   bool run(vtr::task<void>);
#pragma once

#include <cstdint>
#include <iterator>
#include <string_view>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace stream_source_cases {

// A connection to the listener carries bytes both ways.
template <class F>
vtr::task<void> connects(F& f, report& r) {
  auto c = co_await f.source().connect(f.listener_endpoint(), cancel_token{});
  VTR_CONTRACT(r, c.has_value());
  auto a = co_await f.listener().accept();
  VTR_CONTRACT(r, a.has_value());
  auto out = f.buffer();
  out.append(3)[0] = std::byte{7};
  auto w = co_await c->write(std::move(out), cancel_token{}, write_option::flush);
  VTR_CONTRACT(r, w.status && *w.status == 3);
  auto in = co_await a->read(f.buffer());
  VTR_CONTRACT(r, in.status && *in.status > 0 && in.buffer.bytes()[0] == std::byte{7});
  auto back = f.buffer();
  back.append(1)[0] = std::byte{9};
  auto wb = co_await a->write(std::move(back), cancel_token{}, write_option::flush);
  VTR_CONTRACT(r, wb.status && *wb.status == 1);
  auto got = co_await c->read(f.buffer());
  VTR_CONTRACT(r, got.status && *got.status == 1 && got.buffer.bytes()[0] == std::byte{9});
}

// A port nobody listens on: an error (the peer's reset: connection_refused), not a stream;
// a converted source (the fixture's throws_failures, decision 0096) throws it as
// connection_failure.
template <class F>
vtr::task<void> refused(F& f, report& r) {
  if constexpr (converted_fixture<F>) {
    VTR_CONTRACT_THROWS(r, co_await f.source().connect(f.closed_endpoint(), cancel_token{}),
                        vtr::connection_failure, error::connection_refused);
  } else {
    auto c = co_await f.source().connect(f.closed_endpoint(), cancel_token{});
    VTR_CONTRACT(r, !c.has_value());
    VTR_CONTRACT(r, c.error() == error::connection_refused);
  }
}

// A connect whose token is already canceled gives no stream, even to a listener.
template <class F>
vtr::task<void> cancels(F& f, report& r) {
  cancel_source src;
  src.request_cancel();
  auto c = co_await f.source().connect(f.listener_endpoint(), src.token());
  VTR_CONTRACT(r, !c.has_value());
  VTR_CONTRACT(r, c.error() == error::canceled);
}

} // namespace stream_source_cases

inline constexpr const char* stream_source_case_names[] = {"connects", "refused", "cancels"};

template <class F>
report run_stream_source_case(F& f, std::string_view name) {
  using namespace stream_source_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"connects", &connects<F>}, {"refused", &refused<F>}, {"cancels", &cancels<F>}};
  static_assert(std::size(cases) == std::size(stream_source_case_names));
  report r;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(c.fn(f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no stream source contract case of that name";
  return r;
}

} // namespace vtr::io::testing

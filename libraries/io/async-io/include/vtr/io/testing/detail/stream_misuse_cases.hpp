// The cases of stream_contract.hpp about calls that the stream refuses: on a closed end, and an
// open end's misuse. That header's comment states the fixture.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing::stream_cases {

// A stream's operations on a closed end (decision 0096 R10, concepts.hpp): a read pending
// at close() throws state_conflict (closed) with its lease back in the pool, and so do a
// read, a write and shutdown_write() started after it; close() and abort() are noexcept
// and a second close() does nothing.
template <class F, class S>
vtr::task<void> read_expect_closed(F& fixture, S& stream, report& rep) {
  VTR_CONTRACT_THROWS(rep, co_await stream.read(fixture.buffer()), vtr::state_conflict,
                      error::closed);
}
template <class S>
vtr::task<void> close_now(S& stream) {
  stream.close();
  co_return;
}
template <class F>
vtr::task<void> closed_end_throws(F& fixture, report& rep) {
  using S = typename F::stream_type;
  static_assert(noexcept(std::declval<S&>().close()));
  if constexpr (abortable_stream<S>)
    static_assert(noexcept(std::declval<S&>().abort()));
  auto [a, b] = co_await fixture.connect();
  const std::size_t free_before = fixture.buffers_free();
  // b's read suspends first; then b is closed under it.
  co_await vtr::when_all(read_expect_closed(fixture, b, rep), close_now(b));
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  co_await read_expect_closed(fixture, b, rep);
  if (!rep.ok())
    co_return;
  auto out = fixture.buffer();
  out.append(1);
  VTR_CONTRACT_THROWS(rep, co_await b.write(std::move(out)), vtr::state_conflict, error::closed);
  VTR_CONTRACT_THROWS(rep, b.shutdown_write(), vtr::state_conflict, error::closed);
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  b.close();
  a.close();
}

// A stream's misuse of an open end (decision 0096 R10, concepts.hpp): a read into a lease
// with no spare room throws invalid_argument, and a write after shutdown_write() throws
// state_conflict (closed), each with its lease back in the pool; the stream still reads
// what the peer sends.
template <class F>
vtr::task<void> misuse_throws(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  const std::size_t free_before = fixture.buffers_free();
  auto full = fixture.buffer();
  full.append(static_cast<std::uint32_t>(full.tailroom()));
  VTR_CONTRACT_THROWS(rep, co_await b.read(std::move(full)), vtr::invalid_argument,
                      error::invalid_argument);
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  a.shutdown_write();
  auto out = fixture.buffer();
  out.append(1);
  VTR_CONTRACT_THROWS(rep, co_await a.write(std::move(out)), vtr::state_conflict, error::closed);
  VTR_CONTRACT(rep, fixture.buffers_free() == free_before);
  // The shutdown still reaches b as end of stream.
  auto c = co_await b.read(fixture.buffer());
  VTR_CONTRACT(rep, c.status && *c.status == 0);
  a.close();
  b.close();
}

} // namespace vtr::io::testing::stream_cases

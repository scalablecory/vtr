// The cases of stream_contract.hpp about a token: canceled while a read waits, and requested
// before a read or a write begins. That header's comment states the fixture.
#pragma once

#include <cstddef>
#include <cstring>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing::stream_cases {

// Reads until `into` holds `bytes` of them.
template <class S>
vtr::task<void> read_exact(S& from, vtr::lease& into, std::size_t bytes, report& rep) {
  while (into.size() < bytes) {
    auto c = co_await from.read(std::move(into));
    into = std::move(c.buffer);
    VTR_CONTRACT(rep, c.status.has_value());
    VTR_CONTRACT(rep, *c.status > 0);
  }
}

template <class F, class S>
vtr::task<void> read_expect_canceled(F& fixture, S& from, cancel_token stop, report& rep) {
  auto c = co_await from.read(fixture.buffer(), stop);
  VTR_CONTRACT(rep, !c.status.has_value());
  VTR_CONTRACT(rep, c.status.error() == error::canceled);
  VTR_CONTRACT(rep, !c.buffer.empty()); // cancellation still returns the buffer
}

inline vtr::task<void> cancel_now(cancel_source& src) {
  src.request_cancel();
  co_return;
}

template <class F>
vtr::task<void> cancel_pending_read(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  cancel_source src;
  // The read suspends first; then the second child requests cancellation.
  co_await vtr::when_all(read_expect_canceled(fixture, b, src.token(), rep), cancel_now(src));
  if (!rep.ok())
    co_return;
  // The stream stays usable after a canceled read.
  auto out = fixture.buffer();
  std::memcpy(out.append(1).data(), "x", 1);
  auto w = co_await write_all(a, std::move(out));
  VTR_CONTRACT(rep, w.status.has_value());
  auto in = fixture.buffer();
  co_await read_exact(b, in, 1, rep);
  a.close();
  b.close();
}

template <class F>
vtr::task<void> precanceled(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  cancel_source src;
  src.request_cancel();
  co_await read_expect_canceled(fixture, b, src.token(), rep);
  a.close();
  b.close();
}

// Whether a write says that it did not begin: `canceled`, with the lease back and its bytes in it.
inline bool not_begun(const completion<std::size_t>& done, std::size_t size) noexcept {
  return !done.status.has_value() && done.status.error() == error::canceled &&
         !done.buffer.empty() && done.buffer.size() == size;
}

// A write whose token was requested before it began is `canceled` and sends nothing, whatever
// its level and its form, and however much room there is; one without bytes neither flushes nor
// ends the output. The stream is as it was: the next write arrives, as the first bytes there are.
template <class F>
vtr::task<void> precanceled_write(F& fixture, report& rep) {
  auto [a, b] = co_await fixture.connect();
  cancel_source src;
  src.request_cancel();
  const write_mode modes[] = {io::more, io::write, io::flush, io::write | io::end,
                              io::flush | io::end};
  for (const write_mode mode : modes)
    for (const std::uint32_t size : {5u, 0u}) {
      auto out = fixture.buffer();
      std::memcpy(out.append(size).data(), "never", size);
      const auto done = co_await a.write(std::move(out), src.token(), mode);
      VTR_CONTRACT(rep, not_begun(done, size));
    }
  if constexpr (owned_write_stream<typename F::stream_type>) {
    auto out = fixture.buffer();
    std::memcpy(out.append(5).data(), "never", 5);
    const auto done = co_await a.write_owned(std::move(out), src.token(), io::flush | io::end);
    VTR_CONTRACT(rep, not_begun(done, 5));
  }
  if constexpr (gather_write_stream<typename F::stream_type>) {
    auto table = fixture.buffer();
    std::byte text[5];
    std::memcpy(text, "never", 5);
    VTR_CONTRACT(rep, gather::begin(table) && gather::add_copy(table, text));
    const std::size_t size = table.size();
    const auto done = co_await a.write_gather(std::move(table), src.token(), io::flush | io::end);
    VTR_CONTRACT(rep, not_begun(done, size));
  }
  auto out = fixture.buffer();
  std::memcpy(out.append(5).data(), "after", 5);
  auto sent = co_await write_all(a, std::move(out), {}, io::flush | io::end);
  VTR_CONTRACT(rep, sent.status && *sent.status == 5);
  auto in = fixture.buffer();
  co_await read_exact(b, in, 5, rep);
  if (!rep.ok())
    co_return;
  VTR_CONTRACT(rep, in.size() == 5 && std::memcmp(in.bytes().data(), "after", 5) == 0);
  in.clear();
  auto eof = co_await b.read(std::move(in));
  VTR_CONTRACT(rep, eof.status.has_value() && *eof.status == 0);
  a.close();
  b.close();
}

} // namespace vtr::io::testing::stream_cases

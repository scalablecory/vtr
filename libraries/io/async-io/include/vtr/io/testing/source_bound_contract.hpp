// Shared selected B-to-stream lifecycle proof. Fixture connects actual byte streams;
// executor runs the injected acquisition queue and backend event loop. Caller supplies
// a one-buffer selected source/provider and keeps them alive through fixture cleanup.
#pragma once

#include <cstring>
#include <vtr/io/source_bound_stream.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io::testing {

// Concrete executor binding without a portable runtime dependency on executor types.
template <class Executor, class Node>
struct acquire_queue_policy {
  using node_type = Node;
  Executor* executor;
  void post(Node& node) noexcept { executor->post(node); }
  void unpost(Node& node) noexcept { (void)executor->unpost(node); }
};

// Publishes through an owner-core signal supplied by the composition.
template <class Signal>
struct release_publication {
  Signal* signal;
  void operator()() const noexcept { (*signal)(); }
};

namespace source_bound_cases {
// Test-only terminal observation: no operation is awaited and no source is retried.
// A bound failure terminates without unwinding a still-pending native operation.
template <class Operation, class Executor>
vtr::task<void> terminal(Operation& operation, Executor& executor) {
  for (unsigned step = 0; step < 128 && !operation.await_ready(); ++step)
    co_await executor.sleep_for(vtr::time::milliseconds(1));
  if (!operation.await_ready())
    vtr::panic("source contract: native terminal observation exceeded bounded steps");
}

template <class B>
vtr::task<void> send(B& peer, report& result) {
  std::byte storage[4]{std::byte{'d'}, std::byte{'a'}, std::byte{'t'}, std::byte{'a'}};
  auto foreign = vtr::lease::borrow(storage);
  foreign.commit(4);
  auto written = co_await peer.write(std::move(foreign));
  VTR_CONTRACT(result, written.status.has_value());
  VTR_CONTRACT(result, *written.status == 4);
}

template <class F, class Source, class Pool, class Executor>
vtr::task<void> transfer_and_drop(F& fixture, Source& source, Pool& pool, Executor& executor,
                                  report& result) {
  auto [left, peer] = co_await fixture.connect();
  source_bound_stream<typename F::stream_type, Source> reader(std::move(left), source);
  {
    auto read = reader.read();
    co_await send(peer, result);
    co_await terminal(read, executor);
    VTR_CONTRACT(result, read.await_ready());
    VTR_CONTRACT(result, pool.available() == 0); // completed operation retains success
  }
  VTR_CONTRACT(result, pool.available() == 1);
  auto next = reader.read();
  co_await send(peer, result);
  auto got = co_await next;
  VTR_CONTRACT(result, got.has_value());
  VTR_CONTRACT(result, got->size() == 4);
  VTR_CONTRACT(result, std::memcmp(got->bytes().data(), "data", 4) == 0);
  got->reset();
  VTR_CONTRACT(result, pool.available() == 1);
}

template <class F, class Source, class Pool, class Executor>
vtr::task<void> exhaustion_and_cancel(F& fixture, Source& source, Pool& pool, Executor& executor,
                                      report& result) {
  auto [left, peer] = co_await fixture.connect();
  source_bound_stream<typename F::stream_type, Source> reader(std::move(left), source);
  for (int race = 0; race < 3; ++race) {
    auto held = pool.try_acquire();
    cancel_source cancellation;
    auto read = reader.read(cancellation.token());
    const auto failures = pool.stats().acquire_failures;
    co_await executor.sleep_for(vtr::time::milliseconds(1));
    VTR_CONTRACT(result, !read.await_ready());
    VTR_CONTRACT(result, pool.stats().acquire_failures == failures);
    if (race != 0)
      held.reset();
    if (race != 2)
      cancellation.request_cancel();
    VTR_CONTRACT(result, !read.await_ready()); // release/cancel resumes no coroutine
    if (race == 2)
      co_await send(peer, result);
    auto got = co_await read;
    if (race == 2) {
      VTR_CONTRACT(result, got.has_value());
      VTR_CONTRACT(result, got->size() == 4);
      got->reset();
    } else {
      VTR_CONTRACT(result, !got && got.error() == error::canceled);
    }
    held.reset();
    VTR_CONTRACT(result, pool.available() == 1);
  }
}

template <class F, class Source, class Pool, class Executor>
vtr::task<void> close(F& fixture, Source& source, Pool& pool, Executor& executor, bool exhausted,
                      report& result) {
  auto [left, peer] = co_await fixture.connect();
  source_bound_stream<typename F::stream_type, Source> reader(std::move(left), source);
  vtr::lease held;
  if (exhausted)
    held = pool.try_acquire();
  auto read = reader.read();
  reader.close();
  co_await terminal(read, executor);
  VTR_CONTRACT_THROWS(result, read.await_resume(), vtr::state_conflict, error::closed);
  held.reset();
  VTR_CONTRACT(result, pool.available() == 1);
  auto recovered = co_await source.acquire();
  VTR_CONTRACT(result, recovered.has_value());
  recovered->reset();
}
} // namespace source_bound_cases

// Runs actual native I/O and queued acquisition, with bounded scheduler delays used
// solely to observe backend completions; source exhaustion never arms a timer.
template <class F, class Source, class Pool, class Executor>
vtr::task<void> source_bound_contract(F& fixture, Source& source, Pool& pool, Executor& executor,
                                      report& result) {
  result.suite_case = "source completed drop and foreign write";
  co_await source_bound_cases::transfer_and_drop(fixture, source, pool, executor, result);
  if (!result.ok())
    co_return;
  result.suite_case = "source exhaustion release cancellation races";
  co_await source_bound_cases::exhaustion_and_cancel(fixture, source, pool, executor, result);
  if (!result.ok())
    co_return;
  result.suite_case = "close acquisition";
  co_await source_bound_cases::close(fixture, source, pool, executor, true, result);
  if (!result.ok())
    co_return;
  result.suite_case = "close native read";
  co_await source_bound_cases::close(fixture, source, pool, executor, false, result);
}

} // namespace vtr::io::testing

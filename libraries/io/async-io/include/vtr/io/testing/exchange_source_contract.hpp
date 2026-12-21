// Shared actual exchange-native source lifecycle proof. Fixtures connect typed native
// endpoints, expose exhausted/readiness observations and drain native ownership after
// close. Test scheduler delays observe completion; production acquisition uses no timer.
#pragma once

#include <vtr/io/testing/report.hpp>
#include <vtr/io/testing/source_bound_contract.hpp>

namespace vtr::io::testing {
namespace exchange_source_cases {
// Record an observation without abandoning still-issued native operations.
inline void record(report& result, bool passed, const char* expression, int line) noexcept {
  if (!passed && result.ok()) {
    result.expr = expression;
    result.line = line;
  }
}
template <class Fixture, class Reader, class Writer, class Executor>
task<void> exhausted(Fixture& fixture, Reader& reader, Writer& writer, Executor& executor) {
  for (unsigned step = 0; step != 128; ++step) {
    if (fixture.exhausted(reader, writer))
      co_return;
    co_await executor.sleep_for(time::milliseconds(1));
  }
  panic("exchange source contract: exhausted endpoint observation exceeded bound");
}

template <class Fixture, class Pool, class Executor>
task<void> drop_and_reuse(Fixture& fixture, Pool& pool, Executor& executor, report& result) {
  auto [reader, writer] = co_await fixture.connect();
  const std::byte bytes[]{std::byte{'d'}, std::byte{'a'}, std::byte{'t'}, std::byte{'a'}};
  {
    auto read = reader.read();
    auto written = co_await writer.write(bytes);
    VTR_CONTRACT(result, written.has_value());
    co_await source_bound_cases::terminal(read, executor);
    VTR_CONTRACT(result, pool.available() == 0);
  }
  // A lost native lease cannot be reclaimed by fixture cleanup. Diagnose the drop
  // before any registration/operation destructor could mask this failed observation.
  if (pool.available() != 1)
    panic("exchange source contract: successful unawaited data was not released");
  auto next = reader.read();
  auto written = co_await writer.write(bytes);
  VTR_CONTRACT(result, written.has_value());
  auto got = co_await next;
  VTR_CONTRACT(result, got.has_value());
  VTR_CONTRACT(result, got->size() == 4);
  VTR_CONTRACT(result, got->bytes()[0] == bytes[0]);
  got->reset();
  reader.close();
  writer.close();
  co_await fixture.drain(executor);
  VTR_CONTRACT(result, pool.available() == 1);
}

template <class Fixture, class Pool, class Executor>
task<void> cancel_races(Fixture& fixture, Pool& pool, Executor& executor, report& result) {
  const std::byte bytes[]{std::byte{'r'}};
  for (unsigned race = 0; race != 3; ++race) {
    auto [reader, writer] = co_await fixture.connect();
    auto held = pool.try_acquire();
    VTR_CONTRACT(result, !held.empty());
    cancel_source cancel;
    auto read = reader.read(cancel.token());
    auto write = writer.write(bytes);
    co_await exhausted(fixture, reader, writer, executor);
    const auto failures = pool.stats().acquire_failures;
    co_await executor.sleep_for(time::milliseconds(2));
    record(result, pool.stats().acquire_failures == failures, "no recurring acquire", __LINE__);
    if (race != 0)
      held.reset();
    record(result, !read.await_ready(), "release does not resume read inline", __LINE__);
    if (race != 2)
      cancel.request_cancel();
    auto got = co_await read;
    if (race == 2) {
      record(result, got.has_value(), "released read succeeds", __LINE__);
      if (got) {
        record(result, got->size() == 1, "read size is one", __LINE__);
        got->reset();
      }
    } else {
      record(result, !got && got.error() == error::canceled, "read locally canceled", __LINE__);
    }
    held.reset();
    auto written = co_await write;
    record(result, written.has_value(), "foreign write succeeds", __LINE__);
    reader.close();
    writer.close();
    co_await fixture.drain(executor);
    record(result, pool.available() == 1, "all source storage returned", __LINE__);
  }
}

template <class Fixture, class Pool, class Executor>
task<void> close(Fixture& fixture, Pool& pool, Executor& executor, report& result) {
  for (bool exhausted_source : {true, false}) {
    auto [reader, writer] = co_await fixture.connect();
    lease held;
    if (exhausted_source)
      held = pool.try_acquire();
    auto read = reader.read();
    co_await executor.sleep_for(time::milliseconds(1));
    reader.close();
    co_await source_bound_cases::terminal(read, executor);
    VTR_CONTRACT_THROWS(result, read.await_resume(), state_conflict, error::closed);
    writer.close();
    held.reset();
    co_await fixture.drain(executor);
    // A native registration may retain an unused kernel-ready buffer until the
    // binding is destroyed. It is accounted separately from reader-owned storage.
    VTR_CONTRACT(result, pool.available() + fixture.retained_source() == 1);
  }
}

template <class Operation, class Executor>
task<void> consume(Operation& operation, Executor& executor, report& result) {
  co_await source_bound_cases::terminal(operation, executor);
  auto got = co_await operation;
  record(result, got.has_value(), "waiting reader succeeds", __LINE__);
  if (got) {
    record(result, got->size() == 1, "waiting reader gets one byte", __LINE__);
    got->reset();
  }
}

template <class Fixture, class Pool, class Executor>
task<void> several(Fixture& fixture, Pool& pool, Executor& executor, report& result) {
  auto [first_reader, first_writer] = co_await fixture.connect();
  auto [second_reader, second_writer] = co_await fixture.connect();
  const std::byte bytes[]{std::byte{'s'}};
  auto held = pool.try_acquire();
  auto first = first_reader.read();
  auto second = second_reader.read();
  auto first_write = first_writer.write(bytes);
  auto second_write = second_writer.write(bytes);
  co_await exhausted(fixture, first_reader, first_writer, executor);
  co_await exhausted(fixture, second_reader, second_writer, executor);
  held.reset();
  record(result, !first.await_ready() && !second.await_ready(), "release is queued", __LINE__);
  for (unsigned step = 0; step != 128 && !first.await_ready() && !second.await_ready(); ++step)
    co_await executor.sleep_for(time::milliseconds(1));
  if (!first.await_ready() && !second.await_ready())
    panic("exchange source contract: multiple readers failed to progress");
  // Kernel delivery order is unspecified. Observe either winner, then return its
  // storage to let the other actual endpoint progress; no starvation claim follows.
  if (first.await_ready()) {
    co_await consume(first, executor, result);
    co_await consume(second, executor, result);
  } else {
    co_await consume(second, executor, result);
    co_await consume(first, executor, result);
  }
  auto first_sent = co_await first_write;
  auto second_sent = co_await second_write;
  record(result, first_sent.has_value() && second_sent.has_value(), "both writes finish", __LINE__);
  first_reader.close();
  first_writer.close();
  second_reader.close();
  second_writer.close();
  co_await fixture.drain(executor);
  VTR_CONTRACT(result, pool.available() == 1);
}
} // namespace exchange_source_cases

// A refusing paged allocator with no live leases recovers only after the caller
// restores allocation and explicitly publishes. Runs on each actual endpoint.
template <class Fixture, class Pool, class Source, class Recovery, class Executor>
task<void> exchange_source_external_recovery(Fixture& fixture, Pool& pool, Source& source,
                                             Recovery& recover, Executor& executor,
                                             report& result) {
  auto [reader, writer] = co_await fixture.connect();
  const std::byte bytes[]{std::byte{'e'}};
  auto read = reader.read();
  auto write = writer.write(bytes);
  co_await exchange_source_cases::exhausted(fixture, reader, writer, executor);
  exchange_source_cases::record(result, pool.stats().live_bytes == 0, "zero live storage",
                                __LINE__);
  const auto failures = pool.stats().acquire_failures;
  co_await executor.sleep_for(time::milliseconds(2));
  exchange_source_cases::record(result, pool.stats().acquire_failures == failures,
                                "no allocator polling", __LINE__);
  recover();
  source.notify_recovery();
  exchange_source_cases::record(result, !read.await_ready(), "recovery is queued", __LINE__);
  co_await exchange_source_cases::consume(read, executor, result);
  auto sent = co_await write;
  exchange_source_cases::record(result, sent.has_value(), "external recovery write succeeds",
                                __LINE__);
  reader.close();
  writer.close();
  co_await fixture.drain(executor);
  VTR_CONTRACT(result, pool.available() == 1);
}

// Same native READ/drop/reuse, alias-exhaustion/cancellation and close suite for each
// actual exchange backend, with fixed and refusing paged sources supplied by caller.
template <class Fixture, class Pool, class Executor>
task<void> exchange_source_contract(Fixture& fixture, Pool& pool, Executor& executor,
                                    report& result) {
  result.suite_case = "exchange successful unawaited drop and reuse";
  co_await exchange_source_cases::drop_and_reuse(fixture, pool, executor, result);
  if (!result.ok())
    co_return;
  result.suite_case = "exchange exhaustion release cancel races";
  co_await exchange_source_cases::cancel_races(fixture, pool, executor, result);
  if (!result.ok())
    co_return;
  result.suite_case = "exchange several exhausted endpoints";
  co_await exchange_source_cases::several(fixture, pool, executor, result);
  if (!result.ok())
    co_return;
  result.suite_case = "exchange close source wait and native read";
  co_await exchange_source_cases::close(fixture, pool, executor, result);
}
} // namespace vtr::io::testing

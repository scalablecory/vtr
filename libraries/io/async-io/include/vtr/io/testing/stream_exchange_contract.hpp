// Contract suite for stream.hpp's `stream` (decision 0054): the simulator's exchange
// stream natively, and a byte_stream through stream_adapters.hpp's byte_stream_as_stream.
// concepts.hpp's byte_stream has its own suite (stream_contract.hpp). The cases are in
// detail/stream_exchange_cases.hpp.
//
// Fixture requirements:
//   typename F::stream_type;
//   vtr::task<std::pair<stream_type, stream_type>> connect();  // two connected ends
//   bool run(vtr::task<void>);  // drives the backend until the task finishes; false on stall
//   std::size_t buffers_free(); // free buffers of the sources the two ends read into
//
// The cases by name are stream_exchange_case_names (run_stream_exchange_case). The
// contract's panics are separate cases (stream_exchange_panic_names), each of which ends in
// a panic: a test runs each in a forked child (vtr/testing/panics.hpp) on a fresh fixture.
// A case leaves no assumption on the stream's buffering: a write is awaited before its
// bytes are read only when it is small (a few dozen bytes).
#pragma once

#include <iterator>
#include <string_view>
#include <vtr/io/testing/detail/stream_exchange_cases.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

inline constexpr const char* stream_exchange_case_names[] = {"transfer",
                                                             "bulk",
                                                             "issue_order",
                                                             "several_writers",
                                                             "untouched_after_completion",
                                                             "half_close",
                                                             "shutdown_alone",
                                                             "cancel_read_local",
                                                             "read_through_writes",
                                                             "precanceled",
                                                             "cancel_queued_write",
                                                             "close_ends_outstanding",
                                                             "peer_close",
                                                             "abort_resets_peer"};
inline constexpr const char* stream_exchange_panic_names[] = {"abandoned_write", "abandoned_read",
                                                              "second_read"};

// Runs the case `name` (either list) on the fixture.
template <class F>
report run_stream_exchange_case(F& fixture, std::string_view name) {
  using namespace exchange_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"transfer", &transfer<F>},
      {"bulk", &bulk<F>},
      {"issue_order", &issue_order<F>},
      {"several_writers", &several_writers<F>},
      {"untouched_after_completion", &untouched_after_completion<F>},
      {"half_close", &half_close<F>},
      {"shutdown_alone", &shutdown_alone<F>},
      {"cancel_read_local", &cancel_read_local<F>},
      {"read_through_writes", &read_through_writes<F>},
      {"precanceled", &precanceled<F>},
      {"cancel_queued_write", &cancel_queued_write<F>},
      {"close_ends_outstanding", &close_ends_outstanding<F>},
      {"peer_close", &peer_close<F>},
      {"abort_resets_peer", &abort_resets_peer<F>},
      {"abandoned_write", &abandoned_write<F>},
      {"abandoned_read", &abandoned_read<F>},
      {"second_read", &second_read<F>},
  };
  static_assert(std::size(cases) ==
                std::size(stream_exchange_case_names) + std::size(stream_exchange_panic_names));
  report rep;
  for (const auto& known : cases) {
    if (name != known.name)
      continue;
    rep.suite_case = known.name;
    if (!fixture.run(guarded(known.fn, fixture, rep)))
      rep.expr = "did not complete (stall or timeout)";
    return rep;
  }
  rep.suite_case = "unknown case";
  rep.expr = "no stream exchange contract case of that name";
  return rep;
}

} // namespace vtr::io::testing

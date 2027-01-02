// Contract suite for receive_stream implementations (receive_stream.hpp): wait, data, consume
// and take, each rule of that header in a case of its own (detail/receive_cases.hpp).
//
// Fixture requirements, beside those of stream_contract.hpp (stream_type, connect, buffer, run):
//   vtr::task<void> pause(vtr::time::duration);   // on the backend's clock
//   static constexpr vtr::time::duration settles; // after it, what was sent has arrived
//   std::size_t most_unread();  // bytes that a stream takes at most while nobody consumes
//                               // (its window); 0: no bound
//   std::size_t held();         // bytes of buffers that the streams hold for receiving
//   static constexpr bool drops_at_a_reset = true; // may be left out. The system is Windows: with
//                               // a reset it drops what nobody has received yet, and may send
//                               // none for a connection whose end it has sent
// The writers' side is the stream's own write. receive_cases::consumes_too_much is run by a test
// that expects the panic.
#pragma once

#include <iterator>
#include <string_view>
#include <vtr/io/receive_stream.hpp>
#include <vtr/io/testing/detail/receive_cases.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

// The cases by name, as stream_contract.hpp's.
inline constexpr const char* receive_case_names[] = {"looks_and_consumes",
                                                     "messages",
                                                     "less_ends_no_wait",
                                                     "joins",
                                                     "piece_stays",
                                                     "only_consume_opens",
                                                     "ends",
                                                     "end_joins",
                                                     "fills",
                                                     "full_joins_nothing",
                                                     "cancel_loses_nothing",
                                                     "reset_keeps_the_piece",
                                                     "reset_ends_a_wait",
                                                     "reset_after_the_end",
                                                     "reset_that_a_write_hears",
                                                     "single_bytes_hold_little",
                                                     "parts_stop_nobody",
                                                     "closed_throws",
                                                     "closed_before_it_ran",
                                                     "takes",
                                                     "taking_opens",
                                                     "who_waits_holds_nothing"};

template <class F>
  requires receive_stream<typename F::stream_type>
report run_receive_case(F& fixture, std::string_view name) {
  using namespace receive_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"looks_and_consumes", &looks_and_consumes<F>},
      {"messages", &messages<F>},
      {"less_ends_no_wait", &less_ends_no_wait<F>},
      {"joins", &joins<F>},
      {"piece_stays", &piece_stays<F>},
      {"only_consume_opens", &only_consume_opens<F>},
      {"ends", &ends<F>},
      {"end_joins", &end_joins<F>},
      {"fills", &fills<F>},
      {"full_joins_nothing", &full_joins_nothing<F>},
      {"cancel_loses_nothing", &cancel_loses_nothing<F>},
      {"reset_keeps_the_piece", &reset_keeps_the_piece<F>},
      {"reset_ends_a_wait", &reset_ends_a_wait<F>},
      {"reset_after_the_end", &reset_after_the_end<F>},
      {"reset_that_a_write_hears", &reset_that_a_write_hears<F>},
      {"single_bytes_hold_little", &single_bytes_hold_little<F>},
      {"parts_stop_nobody", &parts_stop_nobody<F>},
      {"closed_throws", &closed_throws<F>},
      {"closed_before_it_ran", &closed_before_it_ran<F>},
      {"takes", &takes<F>},
      {"taking_opens", &taking_opens<F>},
      {"who_waits_holds_nothing", &who_waits_holds_nothing<F>},
  };
  static_assert(std::size(cases) == std::size(receive_case_names));
  report results;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    results.suite_case = c.name;
    if (!fixture.run(guarded(c.fn, fixture, results)) && results.ok())
      results.expr = "did not complete (stall or timeout)";
    return results;
  }
  results.suite_case = "unknown case";
  results.expr = "no receive contract case of that name";
  return results;
}

} // namespace vtr::io::testing

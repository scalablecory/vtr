// Calls that must not compile (log_refused_N, -DVTR_CASE=N): 0 is well-formed and must
// compile; 1 to 6 are malformed templates, refused by the parse
// (malformed_message_template); 7 passes the wrong number of arguments; 8 is an
// operation's message with max_fields placeholders (malformed_message_template); 9 logs in
// a category without a level slot.
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>

namespace {
struct clock0 {
  vtr::time::instant now() noexcept { return {}; }
};
} // namespace

void refused() {
  using namespace vtr;
  clock0 c;
  using R = log::recording_sink<1>;
  log::logger<log::config, log::sinks<R>> lg(time::clock_ref(c), log::sinks<R>(R{}));
#if VTR_CASE == 0
  lg.info<log::cat::app, "ok {a} {{b}}">(1);
#elif VTR_CASE == 1
  lg.info<log::cat::app, "unclosed {a">(1);
#elif VTR_CASE == 2
  lg.info<log::cat::app, "empty {}">(1);
#elif VTR_CASE == 3
  lg.info<log::cat::app, "stray }">();
#elif VTR_CASE == 4
  lg.info<log::cat::app, "bad {a-b}">(1);
#elif VTR_CASE == 5
  lg.info<log::cat::app, "twice {a} {a}">(1, 2);
#elif VTR_CASE == 6
  lg.info<log::cat::app, "{a}{b}{c}{d}{e}{f}{g}">(1, 2, 3, 4, 5, 6, 7);
#elif VTR_CASE == 7
  lg.info<log::cat::app, "one {a}">(1, 2);
#elif VTR_CASE == 8
  // An operation's message leaves the last field slot to its link (decision 0238 item 2).
  auto op = lg.start<log::cat::app, "{a}{b}{c}{d}{e}{f}">(1, 2, 3, 4, 5, 6);
#elif VTR_CASE == 9
  // With level slots, a category's id must have one.
  struct slots : log::config {
    static constexpr std::size_t level_slots = 4;
  };
  log::logger<slots, log::sinks<R>> lv(time::clock_ref(c), log::sinks<R>(R{}));
  lv.info<log::cat::mdns, "id 7">();
#endif
}

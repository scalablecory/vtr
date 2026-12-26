// Prints what the GPSDO HAT says on its serial line: hatproto_watch < /dev/ttyAMA0
#include <cstdio>
#include <vtr/hatproto/text_reader.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

int main() {
  hatproto::text_reader hat;
  for (int c; (c = std::getchar()) != EOF;) {
    if (!hat.feed(char(c)))
      continue; // in the middle of a line, or one of the receiver's
    if (const auto* second = hat.as<hatproto::pvtrt>()) {
      std::printf("%s UTC, %s", timebase::format(second->utc()).c_str(), describe(second->mode));
      if (const auto good_to = second->good_to())
        std::printf(", good to %.1f ns", good_to->ns());
      if (const auto pulse = second->gnss_pulse())
        std::printf("; the pulse of GPS came %+.1f ns after it", pulse->behind().ns());
      std::puts("");
    } else if (const auto* state = hat.as<hatproto::pvtrs>()) {
      std::printf("%d satellites; %s\n", state->satellites,
                  hatproto::describe_alarms(state->alarms));
    } else if (const auto* at = hat.as<hatproto::pvtrx>()) {
      std::printf("PPS was at your clock %llu.%06u\n",
                  static_cast<unsigned long long>(at->count.cycles), at->count.millionths());
    } else if (const auto* answer = hat.as<hatproto::command>()) {
      std::printf("%.*s:", int(answer->name.size()), answer->name.data());
      for (int i = 0; i < answer->arg_count; ++i)
        std::printf(" %.*s", int(answer->args[i].size()), answer->args[i].data());
      std::puts("");
    }
  }
  if (const auto wire = hat.counters(); wire.damaged > 0)
    std::printf("%llu damaged lines\n", static_cast<unsigned long long>(wire.damaged));
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("what it said"), 1;
}

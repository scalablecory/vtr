// A lamp blinks each second, and once the program is held up for five.
#include <cstdio>
#include <vtr/time/text.hpp>
#include <vtr/time/timer_queue.hpp>

using namespace vtr;

// guide: turn
struct lamp : time::timer_node {};

void blink(time::timer_queue<lamp>& due, time::instant now) {
  while (lamp* light = due.pop_expired(now)) {
    due.repeat(*light, 1_s, now);
    std::printf("%s: blink, and again at %s\n", time::text(now.since_epoch()).c_str(),
                time::text(light->when.since_epoch()).c_str());
  }
}
// guide: end

int main() {
  // guide: use
  time::timer_queue<lamp> due;
  lamp porch;
  porch.when = time::instant{} + 1_s;
  due.insert(porch);

  for (const time::duration at : {1000_ms, 2000_ms, 7300_ms, 8000_ms}) // when the program looks
    blink(due, time::instant{} + at);
  due.erase(porch);
  // guide: end
}

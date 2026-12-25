// A lamp blinks each second, and once the program is held up for five.
#include <cstdint>
#include <cstdio>
#include <vtr/time/text.hpp>
#include <vtr/time/timer_queue.hpp>

using namespace vtr;

// guide: turn
struct lamp : time::timer_node {
  time::duration every = 1_s; // more than zero
};

// Sets the lamp to its first turn after `now`, and leaves out those that are over.
void next_turn(time::timer_queue<lamp>& due, lamp& light, time::instant now) {
  const std::int64_t over = (now - light.when).ns / light.every.ns;
  due.move(light, light.when + light.every * (over + 1));
}
// guide: end

int main() {
  // guide: use
  const time::instant start{};
  time::timer_queue<lamp> due;
  lamp porch;
  porch.when = start + 1_s;
  due.insert(porch);

  for (const time::duration at : {1000_ms, 2000_ms, 7300_ms, 8000_ms}) { // when it looks
    const time::instant now = start + at;
    while (due.next() <= now) {
      lamp& light = *due.first();
      next_turn(due, light, now);
      std::printf("%s: blink, and again at %s\n", time::text(at).c_str(),
                  time::text(light.when - start).c_str());
    }
  }
  due.erase(porch);
  // guide: end
}

// A lamp blinks each second, and once the program is held up for five.
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <vtr/time/timer_heap.hpp>

using namespace vtr;

// guide: turn
struct lamp : time::timer_node {
  time::duration every = time::seconds(1); // more than zero
};

// Sets the lamp to its first turn after `now`, and leaves out those that are over.
void next_turn(lamp& light, time::instant now) {
  const std::int64_t over = (now - light.when).ns / light.every.ns;
  light.when += light.every * (over + 1);
}
// guide: end

int main() {
  // guide: use
  time::timer_heap due;
  lamp porch;
  porch.when = time::instant{} + time::seconds(1);
  due.insert(porch);

  for (const int at : {1000, 2000, 7300, 8000}) { // when the program looks, in ms
    const time::instant now = time::instant{} + time::milliseconds(at);
    while (time::timer_node* node = due.pop_expired(now)) {
      auto& light = static_cast<lamp&>(*node);
      next_turn(light, now);
      due.insert(light);
      std::printf("%d ms: blink, and again at %d ms\n", at,
                  static_cast<int>(light.when.since_epoch().count_ms()));
    }
  }
  due.erase(porch);
  // guide: end
}

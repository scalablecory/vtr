// time: durations and instants, and the intrusive timer heap (insert cannot fail).
#include <cstdio>
#include <initializer_list>
#include <vtr/time/timer_heap.hpp>

int main() {
  using namespace vtr::time;
  timer_heap heap; // no storage of its own: the links live in the nodes
  timer_node a, b, c;
  const instant t0{0};
  a.when = t0 + milliseconds(30);
  b.when = t0 + milliseconds(10);
  c.when = t0 + seconds(1);
  for (timer_node* n : {&a, &b, &c})
    heap.insert(*n);
  heap.erase(c); // cancelled before it fires
  std::printf("next deadline at %lld ms\n", static_cast<long long>(heap.next().ns / 1'000'000));
  int fired = 0;
  while (timer_node* n = heap.pop_expired(t0 + milliseconds(50))) {
    std::printf("fired: %lld ms\n", static_cast<long long>(n->when.ns / 1'000'000));
    ++fired;
  }
  return fired == 2 && heap.empty() ? 0 : 1;
}

// Many pots on one stove, and one list of when each is done.
#include <cstdio>
#include <vtr/time/timer_heap.hpp>

using namespace vtr;

// guide: pots
struct pot : time::timer_node { // the place in the list is part of the pot
  const char* what;
  pot(const char* name, time::instant done) : what(name) { when = done; }
};

int main() {
  const time::instant noon{};
  pot rice("rice", noon + 12_min);
  pot eggs("eggs", noon + 4_min);
  pot soup("soup", noon + 25_min);

  time::timer_heap stove;
  stove.insert(rice);
  stove.insert(eggs);
  stove.insert(soup);

  stove.erase(rice); // somebody took it off early

  stove.erase(soup); // the soup needs longer: out, change it, and in again
  soup.when += 5_min;
  stove.insert(soup);

  while (!stove.empty()) {
    const time::instant now = stove.next(); // here a real kitchen sleeps until then
    while (time::timer_node* done = stove.pop_expired(now))
      std::printf("%2d min: %s\n", static_cast<int>((now - noon).ns / time::minutes(1).ns),
                  static_cast<pot*>(done)->what);
  }
}
// guide: end

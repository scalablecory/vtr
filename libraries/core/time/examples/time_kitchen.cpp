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
  pot rice("rice", noon + time::seconds(12 * 60));
  pot eggs("eggs", noon + time::seconds(4 * 60));
  pot soup("soup", noon + time::seconds(25 * 60));

  time::timer_heap stove;
  stove.insert(rice);
  stove.insert(eggs);
  stove.insert(soup);

  stove.erase(rice); // somebody took it off early

  stove.erase(soup); // the soup needs longer: out, change it, and in again
  soup.when += time::seconds(5 * 60);
  stove.insert(soup);

  while (!stove.empty()) {
    const time::instant now = stove.next(); // here a real kitchen sleeps until then
    while (time::timer_node* done = stove.pop_expired(now))
      std::printf("%2d min: %s\n", static_cast<int>((now - noon).ns / 60'000'000'000),
                  static_cast<pot*>(done)->what);
  }
}
// guide: end

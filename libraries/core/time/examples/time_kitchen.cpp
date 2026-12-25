// Many pots on one stove, and one list of when each is done.
#include <cstdio>
#include <vtr/time/text.hpp>
#include <vtr/time/timer_queue.hpp>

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

  time::timer_queue<pot> stove;
  stove.insert(rice);
  stove.insert(eggs);
  stove.insert(soup);

  stove.erase(rice);                  // somebody took it off early
  stove.move(soup, soup.when + 90_s); // the soup needs longer

  while (const pot* next = stove.first()) {
    const time::instant now = next->when; // here a real kitchen sleeps until then
    while (const pot* done = stove.pop_expired(now))
      std::printf("after %s: %s\n", time::text(now - noon).c_str(), done->what);
  }
}
// guide: end

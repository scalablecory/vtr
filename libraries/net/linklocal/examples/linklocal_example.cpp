// linklocal: the engine alone, time passed in. A host whose first candidate another host
// already holds: the engine waits PROBE_WAIT, probes, hears the conflict, moves to the next
// candidate and claims it. The agent (agent.hpp) does the same over a timer service and a
// host; netstack's link_local_host_adapter is that host on the native stack.
#include <cstdio>
#include <vtr/linklocal/engine.hpp>

using namespace vtr;

int main() {
  const io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0, 1}};
  // A fixed key for the example; a host draws one from its entropy source.
  linklocal::engine e({.seed = random::key{0x1234, 0x5678}, .mac = mac});
  time::instant now{};
  e.start(now);
  const io::ipv4_address taken = linklocal::first_candidate(mac);
  unsigned probes = 0;
  time::instant bound_at{};
  for (int steps = 0; steps < 100 && e.current() != linklocal::state::bound; ++steps) {
    // The other host answers every probe for the address it holds.
    const bool conflict = probes > 0 && e.address() == taken;
    const linklocal::action a = e.step(now, conflict);
    if (a.what == linklocal::action::kind::probe)
      ++probes;
    bound_at = now;
    now = a.next; // after the bind: never
  }
  if (e.current() != linklocal::state::bound || e.address() == taken ||
      !linklocal::is_link_local(e.address()))
    return 1;
  char text[16];
  text[io::format(e.address(), text)] = 0;
  std::printf("claimed %s after %u probes and %llu conflict(s), %lld ms in\n", text, probes,
              static_cast<unsigned long long>(e.stats().conflicts),
              static_cast<long long>(bound_at.ns / 1'000'000));
  return 0;
}

# linklocal

Status: experimental (0.1.0). Decision 0112.

Names: target `vtr::linklocal`, include `<vtr/linklocal/...>`, namespace `vtr::linklocal`.

IPv4 link-local address configuration (RFC 3927): a host with no DHCP lease picks an
address in 169.254/16, checks it with ARP probes, claims it and claims another when it
loses it. A sans-I/O engine and a coroutine driver over a timer service and a host that
probes and configures; it names no stack, and the native stack's side is netstack's
`net::link_local_host_adapter`. When to start and stop it (no lease for a while, a lease
arriving) is the host's policy: `net-config`'s `any_address`, which joins it with `dhcp`,
or the web hosts' `web::link_local` option. [USAGE.md](USAGE.md) shows it in use.

- The first candidate is a hash of the MAC, the same at every start; later ones come
  from a generator keyed by the MAC and an entropy key.
- PROBE_WAIT, PROBE_NUM probes PROBE_MIN to PROBE_MAX apart, ANNOUNCE_WAIT, then bind.
- A conflict while probing or during ANNOUNCE_WAIT moves to the next candidate; from
  MAX_CONFLICTS on, one candidate per RATE_LIMIT_INTERVAL.
- A bound address the stack gives up (its RFC 5227 2.4 defence) is replaced.
- Beside a DHCP client probing a lease on the same stack, the agent's probe series waits
  for the client's and starts again (a host with `probe_taken()`).
- ARP packets from a link-local address go as link-layer broadcast (2.5), through a
  transmit rewrite a composition opts into.

API: `vtr/linklocal/engine.hpp` (`engine`, `engine_config`, `first_candidate`),
`vtr/linklocal/agent.hpp` (`agent`, `host`), `vtr/linklocal/arp.hpp`
(`broadcast_link_local_arp`).

Standards: RFC 3927 (May 2005).

Untrusted input: none (the stack parses the ARP packets; the engine reads only its
verdict, and the rewrite reads frames the stack built).
Footprint gate: `linklocal_footprint`
Compliance matrices (`research/protocols/compliance/`): `rfc3927.md`.

## Files
- `include/vtr/linklocal/engine.hpp`: the state machine, its config, stats and
  actions, the address range.
- `include/vtr/linklocal/detail/engine_impl.hpp`: the engine's bodies and the candidate
  hash.
- `include/vtr/linklocal/agent.hpp`: the driver and the `host` concept.
- `include/vtr/linklocal/arp.hpp`: the transmit rewrite for RFC 3927 2.5.

## Ownership, cancellation, allocation
The engine holds its state by value. The agent keeps pointers to its timer service and
host, which must outlive it; `run()` is one coroutine whose frame comes from the
default pool, held for the agent's whole run. Cancelling `run()`'s token ends a probe
series in progress or unbinds the bound address, then returns; `run()` may be called
again. Nothing else allocates.

### Errors
The engine's and the agent's constructors throw `invalid_argument` (`invalid_argument`)
for a config `valid()` refuses. Nothing else throws: a conflict, a lost address and the
rate limit are outcomes the engine handles; the host's calls are `noexcept` in the
stack's adapter.

## Limits and frames
One task per agent, one frame, no buffers. `run`'s frame is 256 bytes with GCC 14 (debug)
and 208 with Clang 20 (optimized) in `examples/linklocal_cost.cpp` on x86-64, by
`tools/frames/frames.py list`; it comes from the default pool. After `max_conflicts` (10)
conflicts a new candidate is probed at most once per `rate_limit_interval` (60 s). The
count begins anew after an address that was held for that long.

## Known hazards
- **The address-lost hook outlives the agent.** The composition wires
  `stack::set_address_lost_hook` to `lost()`. If the stack lives longer, clear the hook
  before the agent goes. Without the hook a lost address is not replaced.
- **Without the ARP rewrite, a duplicate can stay unseen.** Nothing reports that a
  composition did not attach its device with `broadcast_link_local_arp`. With it, two
  hosts that had one address before their networks were joined can still both keep it for
  long.
- **A DHCP client beside the agent needs a host of its own.** It shares the probe series
  (below) and declares `broadcast_replies()`: `net-config`'s `any_address` has one.
- **One probe series for two.** The stack has one, which a DHCP client and the agent share
  through `net::probe_series` (decision 0112 item 7): a DHCP probe replaces the agent's
  series, the agent waits until the client's ends and probes the same candidate again from
  the start (`engine::interrupted`), and neither reads the other's verdict. A host that
  probes through a plain `net::dhcp_host_adapter` beside the agent still shares the raw
  series; the UEFI host's `link_local_dhcp_host` does not.
- **The rewrite skips segmented frames.** Those the device segments are TCP only, never
  ARP.

## Not supported
- Remembering the last address across restarts (RFC 3927 2.1 allows it for a host with
  storage): the MAC's first candidate stands in.
- More than one interface (RFC 3927 section 3): the agent configures one stack.

## Verification
`linklocal_test`: the engine driven with time passed in (the candidate sequence, the
timing of probes and the claim, conflicts while probing and during ANNOUNCE_WAIT, the rate
limit, loss, stop and restart, `valid()`, a series another prober took started again), the
rewrite on crafted frames, and the agent over the simulator's executor with a scripted
host. `linklocal_stack_test`: the agent on native stacks in the simulator (distinct
addresses, an address in use passed over, a lost address replaced, a lease kept on stop,
ARP replies seen broadcast by a third NIC, another host's probe for the candidate, a DHCP
client's probe series while the agent probes; a stop, and `lost()`, at each 100 ms on a
quiet link and past a taken candidate: `tests/linklocal_sweep_test.cpp`, 2 cases). No year
of simulated time: a bound agent has no timer. `linklocal_example_runs`: a claim past a
taken address. `linklocal_first_runs`: Linux has the first candidate, on a TAP device, and
pings the address that the agent takes instead. Mutations: `tests/mutations.json`. The
hosts' fallback runs in the hello-web twin (`examples/hello-web/sim/twin_link_local.cpp`).

## Benchmarks
`linklocal_bench`: a whole claim through the engine, and the ARP rewrite on a frame that
is not ARP (every frame a host with the option sends). The engine runs a few times a
minute at most, the rewrite once per frame.

| Benchmark | ns/op |
|---|---|
| a whole claim (start, probes, bind, stop) | 99.26 |
| the ARP rewrite on a frame that is not ARP | 1.08 |

Median of 5 runs, 2026-12-16, Intel Core i7-4810MQ (8 hardware threads, not pinned),
Clang 20.1.2 optimized (linux-clang), under the machine lock at load 0.93 (1 min).

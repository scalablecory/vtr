# Self-review: DHCP and mDNS counters in /metrics (12g part (i))

- Date: 2026-12-17. Task: plan 12g (i), DHCP and mDNS counters in `/metrics`; requests by
  version and status only if time allowed. Branch `worktree-agent-a7d21ef5138a9e90c`, last
  commit `d688694f`. The lead merged it on main with no merge notes.

## Process

- The brief's reading order (decision 0116 A1, then the last self-review) worked. Reading
  the three hosts' `metrics_of` first left the change at one line per host.
- The first sim edit read the counters through `env.mdns` behind a run-time check. Every
  metered image would then use `mdns::responder_stats`, even when its header isn't
  included. I switched to `if constexpr` on the option before the first build.

## Inefficiency

- The first twin build failed because `hello_web_sim` doesn't link `dhcp`, so
  `<vtr/dhcp/dhcp.hpp>` wasn't found. One rebuild (45 s). The fill takes any type with the
  counters' member names, so the test now uses a local struct of that shape.
- I wrote the step-2 plan note after running `tools/plan.py write`, so the first
  `ci.sh deps` failed on a stale `PLAN.md`. That rerun cost 74 s.
- The 10 mutation entries took about 16 minutes. Three of them use `hello_web_qemu` as the
  oracle.

## Rework

- None after the merge.

## The work product

- The twin's DHCP case checks the fill on a struct that copies `dhcp::client_stats`'
  member names. A renamed field there fails only the UEFI build, not the twin.

## Scripts and tools

- `ci.sh deps` could say which plan file changed after the last `plan.py write`. Better
  still, a pre-commit step could run `plan.py write` whenever a phase file changed.

## Recommendations

- rule (plan): run `tools/plan.py write` as the last step before each commit that touches
  a phase file, not when ticking.
- script: `ci.sh deps`' stale-plan message names the phase file that changed.

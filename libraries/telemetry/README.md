# telemetry

Status: experimental (0.1.0), first cut.

`vtr/telemetry/counters.hpp`: named counters dumped as `group.name value` lines through a
caller-supplied sink, so a composition can print stack, DHCP, mDNS and HTTP counters to
stderr or the serial console. No registry, no global state, no background work. Tracing and
histograms come later (architecture section on observability).

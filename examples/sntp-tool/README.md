# sntp-tool

`ntp::client` and `ntp::server` on io_uring UDP sockets.

```sh
sntp_tool query 192.0.2.1 [123]   # offset, delay, stratum and leap indicator of one query
sntp_tool serve 12301 60          # answer on 0.0.0.0:12301 for 60 s, then print the counters
sntp_tool poll-name time.test 127.0.0.1 53 123 2   # poll a server by name until 2 samples
sntp_tool sync 60 0 6 192.0.2.1:123 192.0.2.2:123  # the full client for 60 s, polls 1 to 64 s
```

`sync` runs `ntp::full_client` on a software-steered copy of the system's clock, which it
does not change, and prints a line for each adjustment and, for each reply, a `sample`
line with its four times and the filter's and the discipline's state after it
(`sync_trace.hpp` gives the fields): what a run that went wrong needs to be worked out
afterwards. `xleave` before the servers asks for interleaved mode, and after `serve`'s
address answers in it.

`poll-name` resolves the name with `dns::resolver` (a fresh kernel socket per query,
`uring::udp_socket_source`) through `dns::named_endpoint`, and polls it with
`ntp::client::run_named`, which resolves again when the answer's TTL ends.

The local clock is the system's UTC clock taken to TAI with the built-in leap table; the
server says stratum 2 and synchronized (a test tool, not a time source).

The query and the server are `sntp_app.hpp`'s, generic over socket, timers and clock.
`sim.cpp` (ctest `sntp_sim`, label `sim`) is the simulated twin: the same code on two
native-stack hosts in the simulator, fixed seeds. It checks a server 1.5 s ahead measured
exactly once ARP is resolved (the first query's outbound path includes the ARP exchange:
+20 us), a path 10 ms slower from the server shifting the offset by 5 ms (`packet_port`
egress delay), a server stepped back 2 s still answering with its new time, and five
seeds of 20% loss, 5% duplication and 500 us jitter where every answer is within half
its delay of the truth and at least 12 of 20 queries are answered. It found that a reused
client seed accepts a stale reply (the ntp README's hazard): each query takes a fresh key.
The same `sntp_app::poll_named` runs there by name (review P9R-13): a third host serves
DNS, the client resolves `time.test` with `net::udp_socket_source`, gets its samples with
one lookup while the TTL lasts, follows the name to a server 2.5 s ahead once the TTL
ends, and under three seeds of loss, duplication and jitter still gets every sample
within half its delay.

`interop_test.py` (ctest `ntp_interop_chrony`, label `netns`) runs in a user, network and
mount namespace: chronyd serves (local reference, stratum 8, `-x`) and `sntp_tool query`
measures it; `sntp_tool serve` answers and `chronyd -Q` measures it. chronyd's AppArmor
profile lets it read no configuration file of ours and write only under `/run/chrony`, so
the directives go on its command line and `/run/chrony` is a private tmpfs. With dnsmasq
installed it also names a chronyd `time.test` and `sntp_tool poll-name` takes two samples
by name.

`interop_ntpsec_test.py` (ctest `ntp_interop_ntpsec`, label `netns`) does the same with
ntpsec, fetched without root by `tools/interop/fetch-ntpsec.sh` (its package conflicts
with chrony's): `sntp_tool serve 123 100 10.9.0.2` is ntpd's only server, and ntpd must
select it (about 8 s with `iburst` and poll 8 s; it cannot set the clock in the
namespace, which does not keep it from synchronizing); `sntp_tool query` then asks ntpd
and must get stratum 3, after INIT kisses while ntpd was unsynchronized; ntpdig measures
our server too. ntpd refuses loopback server addresses other than its own, so both live
on a dummy link. Mutation: the server not echoing the originate timestamp fails it.

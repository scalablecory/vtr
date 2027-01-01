# ntp tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/ntp/tests/mutations.json`).

## ntp_test: SNTP

`tests/ntp_test.cpp` (`ntp_test`): the codec field for field; timestamp round trips within
2^-32 s, the 2036 wrap in both directions, era resolution about a pivot, the inserted
second of 2016; the short format's saturation; `judge_reply` on a reply 1.5 s ahead over
10 ms paths, and each reason to ignore one (wrong nonce, a request, version 2, zero
transmit, sent before received, 16 s dispersion, our clock running back); kisses and
unsynchronized replies; the server's reply fields, its leap indicator on 2016-12-31,
unsynchronized replies, and the requests it does not answer (replies, broadcasts, versions
0 and 5, short, port 0, no UTC); the rate limit (8 at once, one kiss, silence, one more
after 2 s, another kiss after 10 s); then client against server in the simulator (a 1.5 s
offset over a symmetric path exactly; with jitter, within half the delay over five seeds),
no server (three timeouts), no buffer (attempts waited out, not spun), forged replies from
another address and with a wrong nonce ignored, a RATE kiss ending a query, `run()` held
to 15 s, ended by DENY, backing off on RATE (sends at 0, 32, 96 s: each kiss lengthens the
next pause), and an unsynchronized server refused; a query canceled mid-attempt is
`canceled` with no timeout counted; the rate table survives the server's clock stepping
back an hour (the client is answered at once, then limited afresh); requests from
broadcast and multicast sources go unanswered. The nonce check and the 15 s floor were
each removed and their tests failed. With 1000 other timers armed `run()` polls on its
interval (its pause made to end at the query's start, `[killed]`) (with the bounded heap
full it had polled back to back, then hung, and a query had waited unbounded; arming
cannot fail since decision 0093); a reply stamped in an announced leap second is not used
(it was a second off, failing before its fix). Interoperability: `ntp_interop_chrony`
(examples/sntp-tool) in a network namespace, chronyd 4.5 as server to our client and as
client (`chronyd -Q`) to our server. `client_config::valid` and `server_config::valid`,
each refusal tested, and an invalid client (query, run, run_named) or server (every
request dropped) tested where it is used.

## ntp_full_test and ntp_full_client_test: the full client

`tests/ntp_full_test.cpp` (`ntp_full_test`): interleaved mode without a network (exact to
the timestamps where basic mode is 50 us off for a 100 us late transmit; a lost reply
falls back to basic and recovers; a server without it answers basic; a replayed or stale
interleaved reply is ignored); then the simulated twin (`tests/twin.hpp`: a `clocksim`
oscillator, four servers over asymmetric queueing paths, true time known) asserting
decision 0056's bounds B1 to B6 (as amended) over 12 hours, each scenario on seeds 1 to
12: one step at 6 s (up to 12 s with 30% loss); |time error| under 1 ms after 112 to 192 s
(up to 560 s with loss); largest |time error| after 30 minutes 180 to 246 us (298 us with
loss); the 900-s frequency under 1e-6 after 17 to 19 minutes (24 with loss); RMS 24 to 42
us from 2 to 12 h (46 to 68 us with loss) about the asymmetry's mean of -70 to -152 us;
the liar never a survivor after 10 minutes; a server stepping 1 s at 4 h a falseticker,
never chosen on a stepped sample, and the clock not stepped; at poll 1 (2 s) over a
loopback-like path, a 30 ppm clock 0.25 s off steps once and holds |time error| under 96
us from 12 s and its frequency estimate within 0.37 ppm from 40 s, and with 2 us of
queueing (chrony's noise on loopback) within 1 ppm from 12 to 16 s. Unit tests of the
clock filter (least delay, jitter, popcorn), the selection, the discipline (stepout,
panic, holds) and the engine (loop detection, unsynchronized and unreachable servers, only
samples the filter took reach the discipline, the interleaved resets and move to now, a
step moving the last update and the last event, so a learned frequency error applies from
the step). DENY and RSTR end an association's polling, RATE lengthens it.
`discipline_config::valid` and `engine_config::valid`, and a discipline (every update
refused) or engine (no association added) built with an invalid config. Mutations of every
`valid()` and its refusal: `tests/mutations.json` (`tools/mutate.py --spec`).

`tests/ntp_full_client_test.cpp` (`ntp_full_client_test`): the driver in the simulator,
four servers 1.5 s ahead on one socket: one step, then slews, within 1 ms after ten
minutes. Without correcting a request in flight across a step the clock stepped three
times (0.75 s back and forth). A socket whose send completions come 50 to 450 us late (a
loaded host): T1 is read before the send, and the frequency holds within 0.02 ppm; read
after the completion it was 2.8 ppm off. Interop (examples/sntp-tool):
`ntp_full_interop_chrony_server` (our client against chronyd and two of ours) and
`ntp_full_interop_chrony` (chronyd -x and ours tracking one server at the same time for 50
s).

Snapshot, events and pool (`ntp_full_client_test`): the snapshot's system and per-source
values; the events for state changes, a DENY kiss and a removed server; successful query
events absent on failed sends and buffer exhaustion; a server added during a long poll
polled at once; the pool polling a duplicate address once and running short; an
unreachable source and a DENY source replaced (and not taken again within `hold_out`, the
refused one never, past more replacements than the hold table holds; a full table of
refusals stopping additions); a source unfit for two polls kept; a step of years leaving
each source's dispersion its own; every source unreachable leaving the system
unsynchronized; four sources with a falseticker replaced, on three seeds with 5% loss; a
failed lookup waiting `min_retry`, doubling to `max_retry`. Rotating DNS answers and
chronyd as a real peer through hello-web's host (examples/hello-web, `hello_web_twin`,
`hello_web_linux`, `hello_web_qemu`).

## ntp_late_test: a loaded host

`tests/ntp_late_test.cpp` (`ntp_late_test`, 4 cases): a sample's variance is its own
lateness's and its source's noise, without the samples that came late; half the clock
readings late by a mean of 1 and 4 ms, 1000 seeds each; and two logged runs of `sntp_tool
sync` that had ended 2.6 and 3.2 ppm off, replayed, within 0.5 ppm.

## ntp_full_card_test: a card that refuses

`tests/ntp_full_card_test.cpp` (`ntp_full_card_test`, 5 cases), over the native stack: a
query waits out each of its three attempts and ends as `io`, and succeeds when the card
takes its third request; the full client counts no refused request as sent and goes on; a
server whose answer was refused answers the next request, and after five in a row the next
client's clock is right within 0.1 ms.

## ntp_burst_test: lost requests

`tests/ntp_burst_test.cpp` (`ntp_burst_test`, 18 cases), first the engine in its twin: any
one request of the burst lost, from one server or from each of four, sets the clock at 8
s, not at the next poll (70 s); four lost set it by 14 s; nothing is made up once another
source has set the clock, or after the burst. The requests one server draws in an hour: 21
when silent (8 of them the burst), 6 when it answers RATE (one, then the longer polls), 1
on DENY, 61 to 63 when it loses half, 335 when it answers exactly one in eight; never more
than 8 in 64 s. A server first heard after its burst, or with one to three answers in it,
or unsynchronized through it, is asked at the next poll for what it lacks; one that sent
RATE never is. Then the driver over the native stack: the request DAD keeps from leaving
is made up for (8 s over IPv6, 6 s over IPv4), a late server's burst follows its first
reply, and a RATE kiss stops the request already due.

## The guide's examples

`examples/ntp_first.cpp` (`ntp_first_runs`) asks four servers of
`examples/time_servers.py` over io_uring in a network namespace: an answer 1.25 s ahead, a
DENY kiss, an unsynchronized server and silence (15 s: three tries of 5 s).
`ntp_keep_runs` and `ntp_serve_runs` run the full client and the server in the simulated
office (`examples/office.hpp`), on a fixed seed.

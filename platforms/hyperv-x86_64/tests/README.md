# hyperv-x86_64: the runs on a real Hyper-V

2026-12-22, Hyper-V of Windows build 26300, a Generation 2 VM with one core and 512 MiB on
the Default Switch, booted by `tools/hyperv/hv_run.py`. The client was Windows' own
`curl.exe` on the same PC, which was shared (load average of its WSL about 0.2). Rates say
what these runs did; they are no benchmark.

`web_app_hyperv`: NetVSC 6.1, the disk read, a lease after about 6 s, serving after 8 to 9 s.

`web_app_hyperv_test`, asked by curl:

| What | Result |
|---|---|
| 3,000 requests on one connection | 3,000 answers of 200, each with the greeting, 0.5 s |
| 1,000 requests, a connection each | the same, 0.8 s |
| 1,500 requests, 12 at once | the same, 0.1 s |
| chargen for 10 s | 1,486,175,140 bytes, every one as RFC 864's pattern has it |
| discard, 512 MiB | 536,871,020 bytes sent with the request's head, as many counted |
| both at once for 15 s, 500 requests beside them | 2,081,308,516 bytes as they should be; 268,435,564 sent and counted; 500 answers |

Over all of it: 983,769 frames received and 2,882,885 sent. The driver dropped none it
received, found none malformed and heard nothing unexpected; the bus neither, and it
withheld no page. 720 frames found the send slots full; TCP sent 298 segments again.
Keepalives: none during the requests and chargen, 3 in the 25 s of the discard run, most of
which were idle, 2 in 20 s of rest. A run before this one had the same outcome.

With a transfer each way going on:

| What the host did | What happened |
|---|---|
| the switch disconnected for 8 s | link down, link up; both connections went on: 2,859,077,944 bytes as they should be, 2,146,435,181 sent and counted; 200 requests answered afterwards |
| the VM suspended for 8 s | no word of it; 4,225,842,724 bytes as they should be, 2,146,435,180 sent and counted |
| the adapter removed, another added 10 s later | the adapter ended, the new one had another address; the image finished, as the test image does |

The adapter removed and added again with its old address 5 s later, with a transfer each way
going on: the driver started again, and both connections went on: 3,333,651,752 bytes as they
should be, 2,146,435,181 sent and counted; 200 requests answered afterwards.

`web_app_hyperv`, asked for its page once a second:

| What the host did | What happened |
|---|---|
| another adapter 5 s after the first was removed | "cannot go on: the network adapter has another address; a reset in 60 s"; the next boot took a lease with the new address and served 8.7 s after its start, 73 s after the removal |
| two cores | it says "2 cpu(s)", serves on one and leaves the other alone |
| the port put into VLAN 2 for 15 s | no answer meanwhile, and no word of it: the link stays up. The same request was answered once the port was back |
| the port made a trunk | nothing changes for untagged frames; no tag was sent or seen |
| a disk added, grown and taken away, a DVD drive added and taken away | the boot disk was looked at again, 0.001 s to each request |

What a console does whose far end stops, with a dump of the counters (about 5 KB) every 30 s:

| The runner | The image before `serial_line.hpp` | The image with it |
|---|---|---|
| stays connected and does not read for 98 s | answers until the third dump, 79 s in; then nothing for 19 s, until the runner reads again | 130 of 130 requests answered, the longest in 1.1 ms; "console: 1395 characters lost" |
| disconnects for 93 s | all answered; the text is gone | the same |
| does not connect for the first 70 s | serves; the text is gone | the same |

So a pipe without a reader takes and discards, and one whose reader stalls fills up and holds
the port. In the last row the address, printed again after a change of the link, came first
at 88 s: the 22 requests from then on were answered.

Not seen on a real host: a channel that the host keeps, and a host that falls silent. The
twin has both.

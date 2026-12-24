# hyperv-x86_64: the runs on a real Hyper-V

2026-12-22, Hyper-V of Windows build 26300, a Generation 2 VM with one core and 512 MiB on
the Default Switch, booted by `tools/hyperv/hv_run.py`. The client was Windows' own
`curl.exe` on the same PC, which was shared (load average of its WSL about 0.2). Rates say
what these runs did; they are no benchmark. Their logs were not kept. Later runs with
theirs are on [the board's support
page](../../support/hyperv-x86_64.md#runs-on-the-board).

Most kept logs have "Checkpoint operation for 'vtr-test' failed" beside "Checkpoints have
been disabled", from before the image boots: the runner makes the machine without them.

Two images of the same name, one booted seconds after the other was cut off, in a probe
made after hello-web's failed run (2026-12-23): Windows gave out the dead image's
addresses for `vtr.local`, although the new one had announced its own. In one try the name
led nowhere for 28 s after the new image served; then Windows had its IPv6 address, beside
an IPv4 address of an image long gone. The image's address records live 120 s. A run that
asks by name waits more than two minutes after the last one.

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

That image had 60 send slots and 128 for frames received. The same load again, 2026-12-23,
the load average of the WSL about 2 to 4 before the change and falling from 10 after it:

| The slots | Frames received, sent | Most in use | Refused for want of room | TCP sent again |
|---|---|---|---|---|
| 60 and 128 | 967,648 and 2,738,393 | 60 and about 92 | 282 | 116 |
| as many as the ring and the buffer can need, 2481 and 673 | 947,742 and 2,677,674 | not read | 0 | 126 |

No frame received was dropped in either. So the send slots had been too few, and that was
not why TCP sent segments again.

Random bytes to the image's echo service (`hv_traffic.py echo`, the same day): 268,435,456
sent and as many back in 4.0 s, each as it was sent; 217,314 frames received, none
dropped, 290,446 sent, none refused. TCP sent 1,545 segments again (below). A peer that
sent without waiting saw the exchange stand still after 5 MB. The twin over NetVSC and the
image on QEMU take such a peer, so it is taken to be the two pipes between WSL and the
Windows program, both full; with at most 128 KiB on its way it did not happen.

### Why TCP sends segments again there

Nothing is lost: Windows reports each such segment as a duplicate (D-SACK). Images with
counters in TCP, which are not kept, show two causes (2026-12-23):

- **Windows holds its ACK** while the connection's whole send buffer, 16 KiB, is on its way,
  and answers the tail loss probe that TCP then sends: in one echo 2,271 of the 2,320
  segments sent again were such probes. In another run 2,430 of the 2,507 first ACKs past a
  probe reported the probe itself, so they were made in answer to it and had not waited in
  the ring. The probes help: without them the echo takes 28.0 s, and 8.6 s with none before
  10 ms. The same image on KVM, with a Linux peer, sent 5 probes in an echo.
- **The host reorders**, seldom: a segment sent 304 us after a batch was reported before
  it. RACK took the batch for lost, sent it again and cut the window. One echo with 140
  such segments took 5.9 s. These runs were before RACK's reordering window adapted
  (decision 0234).

With a larger send buffer in the same image:

| Send buffer | 256 MiB echoed | Sent again, each echo | Chargen for 4 s, five times | Sent again, each |
|---|---|---|---|---|
| 16 KiB, as it is | 4.1 to 4.9 s (12 runs) | 2,220 to 2,748 | 167 to 175 MB/s | 12 to 23 |
| 64 KiB | 1.9 to 2.1 s (15 runs) | 106 to 154 | 334 to 359 MB/s | 1 to 45 |
| 128 KiB | 2.3 s (1 run) | 205 | 293 to 311 MB/s | 0 to 2 |

The load average of the WSL was 2 to 5 for the echoes and under 1 for chargen. Outside these
ranges were single echoes of 5.2 s at 16 KiB, and of 2.2 s and 5.9 s at 64 KiB. Five of the
runs at 64 KiB had TCP as it is, ten a RACK with a larger window, and nothing told them
apart. On KVM an echo took 1.9 s with 16 KiB and 1.4 s with 64 KiB.

One echo each with TCP from before RACK's window adapted and with TCP as it is, one boot
each: 2,253 sent again in 4.2 s before, 2,026 in 3.9 s after (load average 3 and 6). The
second is just under what the table gives for 16 KiB, all of it from before the change. One
run each cannot tell that from chance.

#### What segmentation offload would save

`web_app_hyperv_test` with counters of the TSC in the driver and around `hlt`, which are not
kept: chargen to Windows for 3 s, three times a boot (2026-12-23; load average 0.4 to 6). The
core's time is what it was not halted for.

| Send buffer, largest segment | MB/s | Core busy | A frame | of that, the driver's send | the driver's receive |
|---|---|---|---|---|---|
| 16 KiB, 1,460 bytes | 163 to 167 | 40 to 41% | 3.27 to 3.41 us | 0.25 to 0.28 us | 0.10 to 0.12 us |
| 64 KiB, 1,460 bytes, two boots | 287 to 296 | 65 to 66% | 3.23 to 3.32 us | 0.18 to 0.20 us | 0.13 to 0.15 us |
| the same, a third boot | 333 to 343 | 67 to 68% | 2.90 to 2.99 us | 0.10 to 0.11 us | 0.07 to 0.08 us |
| 64 KiB, 730 bytes | 186 to 193 | 43 to 45% | 1.68 to 1.70 us | 0.08 to 0.09 us | 0.07 us |

- **The cost is in the bytes.** A frame of half the size costs half, so what a frame costs
  whatever its size is 0.04 to 0.5 us, by which boot of 1,460 bytes it is set against. The
  bytes' part holds chargen's making of the text, which was not told apart.
- **A larger frame saves at most that**, and the checksum, which the host would then make:
  0.03 to 0.05 us for 1,460 bytes (`ip_bench` on this PC). Together 2 to 19% of the core's
  time.
- **The core is not the limit**: at the highest speed it is idle for a third of the time.

So segmentation offload is not worth building for this. It would be for a sender that keeps
the core busy with bytes it does not make or copy.

#### hello-web and the send buffer

`hello_web_hyperv` with a route that answers 4 MiB, which is not kept, asked by Windows'
`curl.exe`, and `hello_web` on KVM asked from Linux (2026-12-23; one boot each, a value for
each run; the machine was not quiet):

| | 16 KiB | 64 KiB |
|---|---|---|
| Hyper-V, large answers | 108, 115, 115 MB/s | 112, 112, 112 MB/s |
| Hyper-V, small answers, 1 connection | 3,958, 3,919 a second | 3,320, 3,699 a second |
| Hyper-V, small answers, 24 connections | 17,199, 17,657 a second | 14,973, 15,641 a second |
| KVM, large answers | 148, 204 MB/s | 190, 191 MB/s |
| KVM, large answers over TLS | 17, 21 MB/s | 20, 20 MB/s |
| KVM, small answers, 24 connections | 88,998, 87,438 a second | 97,796, 96,382 a second |
| KVM, the page heap with 20 idle connections | 4,672 KiB | 5,680 KiB |

#### hello-web's large answers

The same route and 16 KiB of send buffer, later that day with less running beside it (the
load average of the WSL was 2 to 7; one boot each, a value for each run). The first column of
the table above was the busy machine: the same image then gave 164 to 188 MB/s of HTTP on
Hyper-V, not 108 to 115.

| MB/s | As it is | With the CPU's AES | And 16 KiB response buffers and TLS records |
|---|---|---|---|
| Hyper-V, HTTP | 168, 180, 207 | 173, 200, 202 | 252, 310, 314 |
| Hyper-V, HTTPS/1.1 | 21, 21 | 142, 144 | 184, 183 |
| KVM, HTTP | 223, 219, 221 | 223, 220, 218 | 245, 237, 241 |
| KVM, HTTPS/1.1 | 21, 21, 21 | 157, 157, 157 | 152, 151, 152 |
| KVM, HTTP/2 | 21, 21, 21 | 156, 154, 156 | 151, 152, 155 |
| KVM, HTTP/3 | 3.9 | 4.0 | 3.8 |

- **HTTPS** was the portable AES-GCM: nothing told TLS what the CPU can do.
- **HTTP on Hyper-V** does not wait: the body leaves in writes of 4 KiB, the size of a
  response buffer, each three frames and a signal to the host. If a write costs the same
  whatever its size, these rates make that about 11 us, and 3 us for each frame.
- **HTTP/3** waits for the client's acknowledgements: a stream has at most its send ring on
  its way, 8 KiB, and the client (aioquic) delays its ACK by 1 ms, which took 2 ms with its
  timer. Every round carried 8.0 KiB, and a longer delay made it slower in proportion: 2.0
  MB/s with 3 ms, 0.9 with 8. With a send ring of 32 KiB, KVM gave 13.9 MB/s and the client
  was on the CPU for all of the time (`plan/briefs/windows-pc-patches/`,
  `h3-send-ring.patch`).
- **HTTP/3 on Hyper-V** is the same, 8.0 KiB a round and no more (2026-12-23, with the
  CPU's AES, one run each, load average 1.1): 3.5 MB/s with an ACK delay of 1 ms, 1.8 with
  3, 0.9 with 8. The rounds took 2.3, 4.4 and 9.4 ms; the client's datagrams went through
  the program that leads them to the VM (`tools/hyperv/relay.py`), whose part is in them.
  With that patch, which lends a long answer a ring of 32 KiB: 14.1, 8.0 and 3.5 MB/s
  (load average 6.7), and the page heap held 2,776 KiB after it, 2,744 before.
- Windows' `curl.exe` has no HTTP/2, so that is not measured on Hyper-V.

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
| another adapter 5 s after the first was removed (the image of then; hello-web below has today's) | "cannot go on: the network adapter has another address; a reset in 60 s"; the next boot took a lease with the new address and served 8.7 s after its start, 73 s after the removal |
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

So a pipe without a reader takes and discards, and one whose reader stalls fills up and
holds the port. In the last row the address, printed again after a change of the link,
came first at 88 s: the 22 requests from then on were answered.

Not seen on a real host: a channel that the host keeps, and a host that falls silent. The
twin has both.

## hello-web

`hello_web_hyperv` on the same PC and day, by `tools/hyperv/hv_hello.py`: hello_web's own
QEMU checks (`examples/hello-web/tests/hello_qemu_test.py`) with their Linux clients, led
to the VM's address by a Windows program, and Windows' `curl.exe` where the table says so.

| What hello_web does on KVM | On the real host |
|---|---|
| the boot | clock and timer Hyper-V's, NetVSC 6.1, serving on link-local IPv6 after 5.0 s and on the lease after 5 to 7 s |
| HTTP/1.1, HTTPS/1.1 and HTTP/2, the pinned key, the certificate made for the lease, `/cert` | as on QEMU |
| `POST /items`, up to 60,000 octets, and its refusals | as on QEMU, over both |
| HTTP/3 | five pages on one connection, the dashboard among them; a client followed Alt-Svc from HTTP/2 to it |
| eight requests at once on one HTTP/2 connection | the same |
| the error page, with the names of its frames | the same; the connection and the next one served |
| the dashboard, `/stability`, `/metrics`, `/log.js` | the same, over HTTP and HTTPS |
| the memory gauges at rest | the pools that QEMU's run has, nothing refused |
| the time before NTP's | "time from the host", then moved to NTP's by 80 to 844 ms, of which up to a second is the whole seconds it starts from |
| NTP from the pool | four servers of pool.ntp.org by DNS from the lease; the clock set about 10 s after the lease |
| mDNS | Windows found `http://vtr.local/` and `https://vtr.local/` by itself; DNS-SD's two services answered |
| IPv6 | the link-local address, by `curl.exe` over HTTP and HTTPS, and over HTTP/3 |
| the event log on the console, and live at `/log` | every kind of line that a run has |
| the display's size and grid | 1024x768, 128 columns, 48 rows |
| the log on the display | in Hyper-V's own pictures of the screen, 3 s after the start and up to 27 s: the blue status line, and the log in its colours, from "time from the host" to the clock's move to NTP's. After 67 requests, at 60 s and 140 s: the requests over HTTP/1.1, HTTP/2 and HTTP/3, the older lines scrolled away, the status line counting on |

With a request over HTTP/1.1, HTTP/2 and HTTP/3 in turn, about four of each in 3 s, and
in the first run one connection to `/log`:

| What the host did | What happened |
|---|---|
| the adapter removed, and added 5 s later with its address | nothing failed but what was asked meanwhile; the longest time without an answer 7.5 s. The connection to `/log` went on: 474 events in 95 s |
| the switch disconnected for 8 s, the VM suspended for 8 s | the same, 10.3 s at most |
| another adapter 3 s after the first was removed (the image of then) | a reset after the minute; the next boot served on its new address, 73 to 80 s after the last answer in three runs |
| another adapter 5 s after the first was removed (2026-12-23) | no reset: the image gave up its address, took a lease with another one 4.8 s after the adapter came, and served 12.1 s after the last answer. 83 of 84 requests answered over each of the three |
| the console connected and not read for 65 s, then disconnected for 15 s | 480 of 480 answered, none later than 1.4 s after the one before; "244 console lines cut short" |

With the bus taking its memory back on the host's answer (decision 0201, item 4), the first
row again and a switch disconnected for 6 s, in one boot of 100 s (2026-12-23): 83 of 84
requests answered over each of the three, 7.5 s at most without an answer, and the
connection to `/log` still open at the end. `hv_hello.py events` fails a run past 5 failed
requests or 15 s.

Not seen there, and why:

- Addresses by SLAAC and DHCPv6, and DNS over IPv6: the Default Switch has no router.
  QEMU's tests and the twin over NetVSC have them.
- The link-local IPv4 address: the Default Switch gave a lease even to a port in another
  VLAN. QEMU's test and the twin have it.
- Another machine that already has the name: QEMU's test has it.
- A panic, and an image with only some of Hyper-V's parts: QEMU's tests.

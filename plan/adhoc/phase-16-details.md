# Phase 16: the detail of its long items

From [the plan](../phase-16-performance-loop.md).

## What a longer stall costs

A server of 3,000 connections at 2,000 requests a second that was stopped for 0.5 s lost
no datagram: 1.4 MiB waited, and were gone 50 ms later. Stopped for 2 s, 4 MiB were full
with some 3,800 datagrams. Each connection had one request under way, so 3,000 datagrams
at most were new and the others were repeats, which clients send at each probe timeout.
The kernel dropped 1,379 datagrams during the stall and 1,012 in the 70 ms after it, while
the server worked through what it had; 170 ms after the stall nothing waited. The server
was then idle, and the clients whose requests were lost waited for their next probe, 2 s
and more. That fits one earlier run of ten, which answered 1,259 requests a second (5,283
datagrams dropped) without a stall made on purpose; it did not come again, so its cause is
not shown.

## The shop's image with 10,000 connections by HTTP/2

The image with one core, `browse`, one request at a time on each connection, 12 s, one run
each on 2026-12-29. The computer was in use, so only large differences say something:

| Way | Connections | Hyper-V, requests/s | KVM, requests/s |
|---|---|---|---|
| HTTP/1.1 | 10,000 | 14,053 | 4,601 |
| HTTPS (HTTP/1.1) | 10,000 | | 3,609 |
| h2c | 10,000 | | 2,131 |
| h2 | 10,000 | 2,430 | 2,788 |
| h2 | 1,000 | | 4,230 |
| h2 | 32 | 11,000 | 3,954 |

It is not the handshakes: the load tool makes all connections before the time that counts
begins, for each way, and none was made in it (`new_connections` 0 on Hyper-V by HTTP/1.1
and by h2). It is not TLS alone, since h2c is as slow. The databases computed for 20 % of
their time by h2 on Hyper-V, and for 98 % by HTTP/1.1, so the machine is what is full.

The trace to take: the image's own profile with 10,000 connections by h2c and by HTTP/1.1,
in turn, for the same number of answers; then the instructions of an answer beside the
cache misses, since 10,000 HTTP/2 connections hold more memory than 32.

# QUIC's and HTTP/3's streams from a pool

The item is in [receiving](phase-16-receiving.md); HTTP/2's is in
[the kept read](phase-16-kept-read.md), "HTTP/2's connection". The owner, 2027-01-01, of
HTTP/2: "each request should take its own memory from a pool, though, and not be
preallocated".

## Before

`web::h3`'s connection kept 95,120 bytes of records (107 streams of 696 bytes, 64 packets
of 280, 64 send times), beside 14,832 of its own, idle or not. 100 requests at once were
the most. A GET alone costs server and client 1,110,942 instructions (with the portable
AES), a hundred at once 3,980,198 (with the processor's; `http3_bench`).

## After

| | before | after |
|---|---|---|
| records of an idle connection of `web::h3` | 95,120 B | 0 |
| resident memory of each of 1,000 connections, GCC 14 | 125 KiB | 32 KiB |
| each open request in HTTP/3's core, and its stream in QUIC's | the handlers' places, 696 B | 1,544 B + 760 B |
| requests at once on a connection | 100 | as many as come (10,000 tested) |
| a GET alone, instructions (linux-gcc) | 1,113,639 | 1,107,048 |
| 100 GETs at once | 4,010,675 | 3,041,827 |

## The design

- **A stream's record** comes from `alloc::default_pool` when the stream opens, and goes
  back when both halves have ended. It is found by its ID in the tree that HTTP/2 has
  (`core`'s `id_tree.hpp`).
- **A sent packet's record** is one of a list, oldest first, as many as are on their way.
  An acknowledged or lost one goes back at once, so the list has no holes.
- **Rings** come from the two pools. Nothing is answered or waited for when memory runs
  out (decision 0295), so `ring_timeout`, `gave_way`, `stream_error::no_memory` and the
  small rings' number go. `connection_storage` stays for who wants all in one object (a
  client, a test, a microcontroller): its number is that program's own choice.
- **Credit.** Without `max_streams_bidi` a peer may always open 100 more than it has
  opened, or as many more as it has open; with it, never more than that many at once.

## Who can start a walk, and how often

"Before" is with 107 streams and 64 packets at most; without a number each of these would
have been a way to make the server work for a few bytes.

| What starts it | Before | Now |
|---|---|---|
| A frame that names a stream | all streams | the tree: the logarithm |
| Each event polled | all streams | the front of the list of those with an event |
| Each packet built, and "is there anything to send" | all streams | lists: who owes a frame or lost bytes, who has a packet's worth or a flush, who holds `io::more`'s bytes. Each stream that is looked at puts a frame into the packet, or the look ends after eight |
| The connection's window is shut | all streams, for each look | the list of ready streams is not looked at |
| MAX_DATA | all streams | none: who waits for room in its ring hears of it by an acknowledgment |
| MAX_STREAM_DATA, STOP_SENDING, RESET_STREAM, STREAM_DATA_BLOCKED | all streams, to find one | that stream |
| ACK, also one repeated | all packets | those that it newly acknowledges or shows to be lost, and three: everything older than the newest acknowledged by three numbers is lost and gone (RFC 9002 6.1.1) |
| Loss timer | all packets | those that are lost, and those older than the newest acknowledged, at most three |
| PTO | up to the first live packet | the same, and it doubles its time |
| A key update | none | none |
| A larger or smaller datagram (`larger_datagrams`) | none | all streams, once for each change; a peer causes one by losing large datagrams, three times in ten minutes |
| The close | all streams, once | the same |
| `streams_acknowledged`, asked each turn at a stop and when idle | all streams | a count |
| A stream opened with a high number | all below it, to the credit | the same: each once in the life of a connection |
| Resets without end | the credit was for ended streams alone, and a stream whose reset is not acknowledged has not ended | such streams are taken off the credit, so a client that acknowledges nothing stops at 100 |

HTTP/3's server connection and its server, over the same number of requests:

| What starts it | Before | Now |
|---|---|---|
| A QUIC event, a call for a stream | all records, to find one; after each event all of them again, for what can be written | the tree, and that stream |
| Each turn: written queues, waiting writes, objects whose response is out | all requests | the stream that the event names |
| An insert of QPACK's encoder stream | all requests | the blocked ones, `qpack_blocked_streams` at most |
| A look at the deadlines (`stall_timeout`, `request_times`) | all requests | those that moved since the last look, and those that are late; each deadline of a kind is as long as the others, so a list is in order |
| The first look at the stall deadlines | all requests | all, once in a connection's life |
| A turn's packets have gone, with flushes waiting | all requests | all that wait in a flush, and only when a STREAM frame went, a flush began, or one waits for an acknowledgment |
| The socket refused a datagram | all requests | the same. A client cannot make the socket refuse |
| The last answers at a stop | all request IDs since the connection's start, once | the same |
| The connection's end | all requests | the same |

The flush row is what stays dear: a hundred streams that all wait in a flush are each
asked at every turn in which one of them sends, as before. Each of them has a handler that
the client's request pays for, and a turn that sends nothing asks nobody.

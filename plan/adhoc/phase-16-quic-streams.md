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
| a GET alone, instructions (linux-gcc) | 1,113,639 | 1,107,803 |
| 100 GETs at once | 4,010,675 | 3,101,610 |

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
- **Credit.** Without `max_streams_bidi` a peer may always open 100 more than it has used,
  or as many more as it has used and open; with it, never more than that many at once. A
  stream is used once a frame names it. One that is open only because a higher one is
  (RFC 9000 3.2) has 24 bytes and no more: the connection knows its number, and neither
  HTTP/3 nor the program hears of it. They brought credit at first, and then 17 packets of
  a client that only ever names the highest stream it may were 13 million records.
- **What outlives its stream** keeps its place. HTTP/3 tells QUIC when it works for a
  stream (`works_for`) and when no more, and the client gets no other one meanwhile. So
  `max_streams_bidi` bounds the handlers that run, also those of requests that were reset;
  without it they are taken off the client's credit, as streams are whose reset it has not
  acknowledged.

## Who can start a walk, and how often

"Before" is with 107 streams and 64 packets at most; without a number each of these would
have been a way to make the server work for a few bytes. The question for each row is how
many times one packet of the peer's buys the work, not only how long it is.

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
| A larger or smaller datagram (`larger_datagrams`), also by a change of the client's host | none | none: a stream is looked at with the size of that moment when it sends. It was all streams, for each packet of a client that sends from two addresses in turn |
| PATH_CHALLENGE | one answer of 1,200 bytes for each, and one of 64 records | an answer waits for the congestion window, so who acknowledges nothing gets a window of them (10 packets), then an ACK alone for each of its packets. On a path that isn't the active one each packet from there has one answer, without a record, and three times its bytes until the address is proven |
| A change between two addresses | one PATH_CHALLENGE of ours for each, and one of 64 records | the challenge, within three times the bytes from there; past the window it leaves no record |
| The close | all streams, once | the same |
| `streams_acknowledged`, asked each turn at a stop and when idle | all streams | a count |
| A stream opened with a high number | all below it, to the credit | the same, 24 bytes for each below it, once in its life. They bring no credit: after the first 100 each packet buys one more, unless the client has as many streams in use |
| A handler that goes on after its stream was reset | a new request for each, without end | it holds its place, see "The design" |
| Resets without end | the credit was for ended streams alone, and a stream whose reset is not acknowledged has not ended | such streams are taken off the credit, so a client that acknowledges nothing stops at 100 |

HTTP/3's server connection and its server, over the same number of requests:

| What starts it | Before | Now |
|---|---|---|
| A QUIC event, a call for a stream | all records, to find one; after each event all of them again, for what can be written | the tree, and that stream |
| Each turn: written queues, waiting writes, objects whose response is out | all requests | the stream that the event names |
| An insert of QPACK's encoder stream | all requests | the blocked ones, `qpack_blocked_streams` at most |
| A look at the deadlines (`stall_timeout`, `request_times`) | all requests | those that moved since the last look, and those that are late; each deadline of a kind is as long as the others, so a list is in order |
| The first look at the stall deadlines | all requests | all, once in a connection's life |
| A turn's packets have gone, with flushes waiting | all requests | all that wait in a flush, and only when a STREAM frame went, one waits for nothing but the turn's end, or one waits for an acknowledgment after the socket refused a packet. Each packet of the client's did it until two mutants that lived showed that a flush that was woken had the next turn look again |
| The socket refused a datagram | all requests | the same. A client cannot make the socket refuse |
| The last answers at a stop | all request IDs since the connection's start, once | the same |
| The connection's end | all requests | the same |

What no case shows: that a stream keeps its place when the size of a datagram changes (the
walk over them is gone, and nothing counts it).

- [ ] The flush row is the one that a packet still buys again and again: with N streams
  that all wait in a flush, a MAX_STREAM_DATA for one of them (some 35 bytes) lets one
  STREAM frame go, and all N are asked and their tasks run once. Where `max_streams_bidi`
  is set that is N at the most, as before; without it N is what the client has open. Each
  has a handler waiting, which the client's request paid for, and `write_timeout` ends
  those that take nothing. What would end it: QUIC names the streams whose last octets
  have left, as it names those that were acknowledged, and only they are asked.

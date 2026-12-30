# A QUIC timeout judges by what had arrived

A proposal of an agent's for the item of the same words in
[phase 16](../phase-16-performance-loop.md). Nothing of it is built.

## What is wrong

`quic::driver::serve` moves what waits at its socket into the backlog
(`quic/detail/backlog.hpp`, at most 8 MiB) and serves it in its order. Between two of
these datagrams it gives turns to connections whose timers are due, by the present time.
So a connection's timer can run out while the datagram that would have moved it waits in
memory.

- **PTO:** a probe goes out that nobody needs. No loss is declared and no window shrinks
  by a PTO alone (RFC 9002 6.2). Likely whenever the backlog takes longer than a few round
  trips.
- **Idle timeout, handshake timeout, a path's validation:** the connection or the path
  ends though its client was in time. It takes a datagram that came in the last moments
  before the deadline, no longer before it than the backlog takes.

A stranger can fill the backlog with datagrams that belong to nobody. How long one core
takes for a full one is not measured. It is the first step, for three kinds: short packets
with an unknown connection ID, Initials of 1200 octets, and packets of connections.

## The rule

A timer is due when its deadline is not later than the *horizon*. The horizon is the
present when the backlog is empty, else a time before which nothing arrived that still
waits: that of the look before the one that brought the oldest waiting datagram. It is
kept for each block of 32 KiB and not for each datagram, so it costs 8 octets in 32 KiB.

It cannot stand still while datagrams are served, since they go in their order. A timer is
late by the time that the backlog takes, and by no more, however long a flood lasts.

## Why it is not a line

1. **Two times for one connection.** `connection::on_timeout(now)` looks at every
   deadline. With the present it would also fire those between the horizon and the
   present, so it has to get the horizon. That is before the time of the last `receive` or
   `send`, and `now_` would go back. Either `on_timeout` gets both times, one to judge by
   and one to go on from, or `now_` never goes back.
2. **No buffer.** While the pool is empty nothing leaves the backlog, and a timer may be
   what frees a buffer (an idle connection that ends). The horizon is then the present.
3. **Every place where `serve` compares.** `next_turn(now)`, `next_timeout() <= now` in a
   turn that has another reason, and the deadline of a wait. A timer that is due by the
   present and not by the horizon must not make the wait a spin.
4. **The endpoint's own times.** An unproven handshake's half second (`unproven_for`) and
   a closed connection's record are judged by the present too.
5. **A look that did not empty the socket** (16 calls of 16, or a full backlog) leaves
   datagrams in the system that came before it. The bound for these is the next look that
   empties it; whether they count is to be decided.
6. **Another core's datagrams** (decision 0289). A datagram passed between cores has no
   time of arrival; the ring's entry gets it with this item (`net/detail/passing.hpp` has
   the field, `quic/side_entrance.hpp` does not hand it on). It goes into the same blocks
   and may have come before the look that bounds its block: then its time is the block's.

A socket that cannot hand out what waits (an image's, Windows') has the same question for
its own queue, and no answer here. A driver without a backlog must not change by a byte.

## The tests

On `quic_turns_test`'s hall, whose turns take time (`hall::work`):

- An idle timeout due in 1 ms, a crowd of 200 before it in the backlog, and behind them a
  datagram of that connection that came before the deadline: it stays. Its twin, whose
  datagram came after the deadline: it ends, and at the deadline's place in the order.
- The same with an ACK and the PTO: no probe goes out.
- A flood that never ends: a timer of a connection that says nothing fires, late by no
  more than the backlog takes.
- The pool is empty and the backlog is full: an idle connection ends on time.
- No turn and no wake more than now for a server whose backlog is empty.

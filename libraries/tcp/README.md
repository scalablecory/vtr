# tcp

Status: experimental (0.1.0). Decision 0019.

TCP as a sans-I/O state machine (`vtr/tcp/tcp.hpp`): wrapping sequence numbers, segment
codec, byte rings over caller storage, and `tcp::connection` (handshake, RFC 6298
retransmission with Karn's rule, Reno with NewReno partial ACKs behind the
`congestion_controller` concept, zero-window probing, out-of-order reassembly, RFC 5961
challenge ACKs, orderly and abortive close, TIME-WAIT). The caller passes segments and time
in and pulls segments out; sockets and demultiplexing live in `netstack`.

## Ownership and allocation
No allocation: each connection works in two caller-provided spans (receive and send rings),
which are its independent memory budget. The receive ring bounds the advertised window.

## Verification
`tests/tcp_test.cpp`: two connections over a simulated wire with virtual time, loss,
reordering, targeted drops, wraparound, zero windows, aborts and timeouts.

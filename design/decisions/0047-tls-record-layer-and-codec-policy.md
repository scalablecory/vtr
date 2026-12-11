# 0047: TLS 1.3 record limits, key schedule shape and codec policy

- Status: proposed (decided by Claude under the owner's delegation, 2026-12-11; the owner
  has not reviewed it)
- Date: 2026-12-11
- Phase: 10

## Context
The first slice of `tls` (decision 0045's TLS scope) is the key schedule, the record
layer and the handshake message codec, built before the handshake state machines (which
wait for key exchange, signatures and X.509). RFC 8446 leaves several choices to the
implementation: how a sender honours the AEAD limits of 5.5, what happens at the 64-bit
sequence limit of 5.3, which alert answers failures it does not name, what fixed limits a
heap-free parser has, and how messages are reassembled. These choices shape the API the
state machines will use, so they are recorded now.

## Alternatives
**AEAD limits (5.5).** A: ignore them (most stacks send KeyUpdate only on request; a
connection rarely reaches 2^24.5 records). B: count records per key; tell the caller when
a KeyUpdate is due, and refuse to seal past the limit. C: close the connection at the
limit. A leaves a stated security bound unenforced; C turns a long-lived connection into
a failure. B costs one comparison per record.

**Sequence limit (5.3).** A: allow sequence numbers 0 to 2^64 - 1 with a separate "used
the last one" flag. B: stop at 2^64 - 2, so the counter is compared with its maximum and
never wraps. B loses one record in 2^64 and needs no extra state.

**Key schedule shape.** A: one object with a stage enum, refusing calls out of order at
run time. B: one type per stage (early, handshake, master secret), each constructed from
the previous, so an out-of-order derivation does not compile. B has no run-time state or
error path.

**Reassembly.** A: copy every handshake record into a buffer and parse there. B: return
a message that lies whole in a record as a view into the record (no copy), and copy only
a message split across records into caller-provided storage, which bounds the largest
message. B costs a branch; it saves a copy of almost every message (servers' flights fit
one record).

**Unspecified alerts and fixed limits.** Where RFC 8446 names no alert, follow the
closest rule in section 6 and what deployed stacks send, so a peer's logs read sensibly.

## Decision
- Suites are types carrying `max_records` (floor(2^24.5) = 23,726,566 for AES-GCM; the
  sequence limit for ChaCha20-Poly1305, which 5.5 says wraps first). `key_update_due()`
  is true from half the limit; `seal` refuses (`internal_error`) at the limit, so a
  connection layer that ignores the hint stops sending rather than exceeding the bound
  (B). The receive side enforces only the sequence limit: 5.5 bounds what a sender
  encrypts, and a forgery attempt ends the connection (bad_record_mac).
- Sequence numbers stop at 2^64 - 2 in both directions (B): `seal` then refuses
  (`internal_error`), and `open` refuses the record that would need 2^64 - 1
  (`unexpected_message`: the peer failed to rekey, 5.3).
- `legacy_record_version` is ignored on receipt, as 5.1 requires ("MUST be ignored for
  all purposes"); for protected records the received header is the AEAD's associated
  data, so a changed version fails the tag. Records are written with 0x0303, and the
  caller may ask for 0x0301 on the first ClientHello.
- The key schedule is three types (B). Secrets are move-only, wiped on destruction and on
  move, and copied only by `clone()`.
- Reassembly is zero-copy for whole messages (B); the caller's storage size is the
  message limit.
- Alerts where RFC 8446 names none: a ciphertext shorter than a tag is `bad_record_mac`
  (it cannot be deprotected, 5.2; a lone valid tag opens to an empty inner plaintext,
  refused as `unexpected_message` by 5.4's rule); a duplicated extension, a binder count
  that differs from the identity count, a message larger than the reassembly storage and
  more key shares than the limit are `illegal_parameter`; more extensions than the limit
  in one block is `decode_error`; refusals of the caller's own requests (sealing too much,
  a short output buffer) are `internal_error`.
- Fixed limits: 32 extensions per block (a ClientHello from a current browser carries
  about 18 including GREASE), 16 key shares per ClientHello (clients send one to three),
  the caller's storage for a message split across records. A certificate list is read
  lazily (no table, no count limit).
- Rejecting 0-RTT (decision 0045) needs the server to skip the client's early data (RFC
  8446 4.2.10): `receive_rules::early_data_skip` counts the bytes of undecryptable (or,
  after a HelloRetryRequest, unprotected application_data) records skipped, refusing with
  `unexpected_message` past the budget; the first record that decrypts ends the skipping.
- The padding is stripped by scanning from the end, which takes time proportional to the
  padding (5.4 notes this as a known channel). It is listed as a hazard in the README
  rather than made constant-time: the scan touches only the padding, whose length the
  record length already bounds.

## Consequences
- The connection layer must send a KeyUpdate when `key_update_due()` is true; until the
  state machines exist, nothing does, and a sender that reaches the limit stops.
- The extension and key-share limits refuse hellos beyond them; if a client is ever seen
  sending more, the limits grow (the cost is 24 and 24 bytes of stack per entry).
- Revisit the padding scan if a constant-time requirement is placed on record lengths.

## Evidence
- RFC 8446 sections 4.2, 4.2.10, 5.1 to 5.5, 6 and 7, read 2026-12-11.
- RFC 8448 traces, all five, as test vectors (`libraries/security/tls/tests/vectors/`).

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

## Amendment 1 (2026-12-11): the client and server state machines

Status: proposed, decided by Claude under the delegation; the owner has not reviewed it.

The state machines (`connection.hpp`, `client.hpp`, `server.hpp`, `ticket.hpp`,
`authenticate.hpp`, `provider.hpp`) settle these choices:

- **Sans-I/O, one record per step.** `receive(in, out)` frames and handles at most one
  record and returns a `step`: bytes consumed, bytes written to `out` (records for the
  peer), and at most one event (handshake done, data, ticket, peer closed, peer canceled,
  failed). A record with several messages that each make an event is kept pending and
  reported with `consumed = 0` until its last message; the caller calls again. Output is
  written straight into the caller's `out` (no internal output buffer), and a handshake
  message is split across records in place when it passes 2^14 bytes. Alternatives: an
  internal output queue (a buffer per connection the caller does not size) or callbacks
  (a coroutine-hostile shape). No transport adapter yet: the tests and the OpenSSL
  interop peer drive the state machines over memory and blocking sockets.
- **Views live until the next call.** `step::data` (application data, and a ticket's
  bytes) views the caller's input or the reassembly storage. A client's `session` holds
  no view of a record: the caller copies the ticket bytes and points the session at the
  copy (a view kept in the session was a use-after-free that ASan and the OpenSSL interop
  test both found).
- **One key share, the first group.** The client sends one share, for its provider's first
  group; any other group costs a HelloRetryRequest. The server takes the first of its
  groups for which the client sent a share, and asks for its first group the client
  supports only when no share fits (a round trip is dearer than its group preference).
  Its cipher-suite preference wins.
- **Middlebox compatibility (D.4) on by default** on the client (a session ID and
  change_cipher_spec); the server sends change_cipher_spec after its first handshake
  message whenever the client's session ID is not empty.
- **No padding** is sent; received padding is accepted.
- **What the client checks against what it sent.** Every extension of a ServerHello,
  HelloRetryRequest or EncryptedExtensions must be one the ClientHello carried (a 64-bit
  mask of the types sent), except the HelloRetryRequest's cookie; early_data in
  EncryptedExtensions is always unsupported_extension (the client never sends early
  data). A CertificateRequest is answered with an empty Certificate (client certificates
  are out of scope, decision 0045); a non-empty request context in the handshake is
  illegal_parameter. A NewSessionTicket whose lifetime is over 7 days is
  illegal_parameter (4.6.1 "MUST NOT"; RFC 8446 names no alert); a lifetime of 0 is
  discarded without an event.
- **Tickets are self-encrypted** (`ticket_keys`): AES-256-GCM, a nonce of the key's 32-bit
  id and a 64-bit counter that is also the AAD, at most 2^32 tickets per key, a current
  and a previous key (rotation is the caller's, with its generator). A ticket carries the
  suite, issue time, lifetime, age_add and the PSK. The server checks the lifetime and
  that the PSK's hash is the suite's; it does not check the obfuscated age (only 0-RTT
  needs it, and 0-RTT is refused) and keeps no single-use list: a replayed resumption
  ClientHello gets an answer under a fresh server random and key share that the replayer
  cannot finish (RFC 8446 8 concerns 0-RTT). Up to `max_psk_identities` (4) identities are
  tried, each one AEAD open. A ticket nonce is 2 bytes (0, index). Only psk_dhe_ke is
  offered and accepted.
- **SNI policy.** The server takes a list of names (case-insensitive); an unknown name is
  unrecognized_name; an empty list accepts any name and does not acknowledge it. The
  client sends server_name only for a DNS name (RFC 6066 3: not for an IP literal) and
  checks the certificate against either. One credential (chain and key) per server.
- **Rejected early data** is skipped up to `early_data_skip` (64 KiB) bytes.
- **The x509 adapter lives in tls** (`authenticate.hpp`: `x509_signature_verifier`,
  `x509_authenticator`), so x509 does not depend on tls; its errors map to alerts by
  `x509::to_alert`, whose values are TLS's.
- **A test-only hook**, `P::rewrite_outgoing`, lets a provider replace a handshake message
  before it is hashed and sent; the RFC 8448 trace tests use it to send the traces' hellos,
  which carry extensions vtr does not implement. A provider without it compiles no trace
  of the hook.
- **Generators.** Any type with `bool generate(span)` may be a provider's generator; a
  group's share then comes from its bytes as the private key (crypto's DRBG goes to the
  key type's own `generate`).

Consequences: a caller must loop on `receive` until it reports nothing consumed, nothing
written and no event; it owns the input buffer and must not compact it while it reads a
step's data. Revisit the single-share policy if a peer is seen whose first group is not
X25519 often enough to make the retry matter.

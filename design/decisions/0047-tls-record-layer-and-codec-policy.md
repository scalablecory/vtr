# 0047: TLS 1.3 record limits, key schedule shape and codec policy

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-11; the owner
  has not reviewed it)
- Date: 2026-12-11
- Phase: 10
- Governs: `examples/https/`, `libraries/security/tls-stream/`, `libraries/security/tls/`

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
- **1.** Suites are types carrying `max_records` (floor(2^24.5) = 23,726,566 for AES-GCM; the
  sequence limit for ChaCha20-Poly1305, which 5.5 says wraps first). `key_update_due()`
  is true from half the limit; `seal` refuses (`internal_error`) at the limit, so a
  connection layer that ignores the hint stops sending rather than exceeding the bound
  (B). The receive side enforces only the sequence limit: 5.5 bounds what a sender
  encrypts, and a forgery attempt ends the connection (bad_record_mac).
- **2.** Sequence numbers stop at 2^64 - 2 in both directions (B): `seal` then refuses
  (`internal_error`), and `open` refuses the record that would need 2^64 - 1
  (`unexpected_message`: the peer failed to rekey, 5.3).
- **3.** `legacy_record_version` is ignored on receipt, as 5.1 requires ("MUST be ignored for
  all purposes"); for protected records the received header is the AEAD's associated
  data, so a changed version fails the tag. Records are written with 0x0303, and the
  caller may ask for 0x0301 on the first ClientHello.
- **4.** The key schedule is three types (B). Secrets are move-only, wiped on destruction and on
  move, and copied only by `clone()`.
- **5.** Reassembly is zero-copy for whole messages (B); the caller's storage size is the
  message limit.
- **6.** Alerts where RFC 8446 names none: a ciphertext shorter than a tag is `bad_record_mac`
  (it cannot be deprotected, 5.2; a lone valid tag opens to an empty inner plaintext,
  refused as `unexpected_message` by 5.4's rule); a duplicated extension, a binder count
  that differs from the identity count, a message larger than the reassembly storage and
  more key shares than the limit are `illegal_parameter`; more extensions than the limit
  in one block is `decode_error`; refusals of the caller's own requests (sealing too much,
  a short output buffer) are `internal_error`.
- **7.** Fixed limits: 32 extensions per block (a ClientHello from a current browser carries
  about 18 including GREASE), 16 key shares per ClientHello (clients send one to three),
  the caller's storage for a message split across records. A certificate list is read
  lazily (no table, no count limit).
- **8.** Rejecting 0-RTT (decision 0045) needs the server to skip the client's early data (RFC
  8446 4.2.10): `receive_rules::early_data_skip` counts the bytes of undecryptable (or,
  after a HelloRetryRequest, unprotected application_data) records skipped, refusing with
  `unexpected_message` past the budget; the first record that decrypts ends the skipping.
- **9.** The padding is stripped by scanning from the end, which takes time proportional to the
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

## Amendment 2 (2026-12-11): session binding, exporters, record_size_limit, the transport adapter

Status: proposed, decided by Claude under the delegation; the owner has not reviewed it.

The owner's rule is "no RFC deviations", so requirements amendment 1 left to the caller
are now the library's:

- **A session is bound to the name it was issued under** (RFC 8446 4.6.1: a client
  resumes only with a server name the certificate was valid for; 4.2.11: a PSK is used
  with the ALPN protocol it was issued for). The binding is
  `Hash(u8 len || lower-case name || u8 len || ALPN)` under the suite's hash
  (`detail::session_binding`). The client keeps `Hash(name, "")` in its `session` and
  offers a session only when its configured name gives the same value (a trailing dot and
  letter case do not matter). The server puts `Hash(SNI, selected ALPN)` in the sealed
  ticket state (version 2; version 1 tickets no longer open) and refuses, as an identity
  it cannot use, a ticket whose binding differs from this hello's SNI and the ALPN it
  selects. Alternatives: a binding callback from the caller (every caller would have to
  get it right), or the raw name in the ticket (up to 255 bytes in every ticket).
  Because the client binds to the name alone, a server that changes the ALPN it selects
  refuses the session and a full handshake follows, which is the RFC's intent.
- **Exporters (7.5)** are a provider feature: `with_exporter<P>` keeps the exporter master
  secret (one digest per connection) and adds `export_keying_material(label, context,
  out)`; a provider without it has neither the member nor the code. No context and an
  empty context are the same in TLS 1.3, as OpenSSL treats them.
- **record_size_limit (RFC 8449)** is a provider feature: `with_record_size_limit<P, N>`
  (64 <= N <= 2^14 + 1) offers N in the ClientHello or answers it in
  EncryptedExtensions (the server answers only a client that offered it), refuses a
  protected record whose inner plaintext would exceed N once the peer has acknowledged
  it (record_overflow, checked on the record's length), and seals at most the peer's
  limit minus one content bytes per record (no padding, so the limit is never reached by
  padding). Unprotected records are not limited (RFC 8449 4). Without the feature the
  extension is unsupported_extension in EncryptedExtensions and ignored in a ClientHello.
- **Padding.** No SHOULD in RFC 8446 asks for padding (5.4 makes it optional), and none
  is sent; RFC 7685's ClientHello padding extension is a workaround for one TLS 1.2
  middlebox bug, not required: not sent.
- **2^32 tickets per key** is tested through `ticket_keys_test_access`, a class template
  `ticket_keys` befriends and only a test specializes (it moves a key's counter to the
  end of its range); a composition that never names it compiles nothing of it.
- **The transport adapter** (`tls-stream`, a separate component so a composition that
  drives the state machines itself does not depend on async-io): `tls::stream_state`
  owns the transport and three caller buffers (received records, records to send,
  plaintext held while the transport is busy); `tls::stream` is a handle to it and an
  `io::byte_stream`. One sender, the pump (a detached task started when there is
  something to send), seals and writes; writes are coalesced while a transport write is
  in flight (Nagle's rule, per record). `flush` waits until everything is accepted by the
  transport, the last transport write carrying `flush`; `flush_and_shutdown_write` and
  `shutdown_write()` send close_notify in the same transport write as the last record,
  with the transport's `flush_and_shutdown_write`. `close()` is an abort (the transport
  closes; no close_notify): the graceful end is a shutdown first, which the HTTP server
  always does. A transport EOF without close_notify is reported as connection_reset (a
  truncation, 6.1). Alternatives: a write that seals and awaits its own transport write
  (no coalescing, and a synchronous `shutdown_write()` could not send close_notify
  without a task anyway), or buffering until an explicit flush (the stream contract's
  writes with no option must still arrive, as TCP's do under Nagle).

# tls

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045, 0046.

TLS 1.3 (RFC 8446), sans-I/O and transport-agnostic: the caller moves bytes, the library
frames, protects and parses them. This first slice is everything that needs only hashes,
HKDF and AEADs: the key schedule, the record layer and the handshake message codec with
reassembly. The client and server state machines come once `crypto` has key exchange,
signatures and a DRBG and `x509` exists (phase 10). Portable, freestanding, no
allocation, no exceptions: every refusal is a `std::expected` carrying the alert to send.

## API

- `vtr/tls/key_schedule.hpp` (RFC 8446 7): `early_secret<H>` (from a PSK or none) ->
  `handshake_secret<H>` (with the (EC)DHE secret) -> `master_secret<H>`, each deriving
  its stage's traffic, exporter and resumption secrets from a transcript hash;
  `transcript<H>` (with `replace_with_message_hash` after a HelloRetryRequest);
  `hkdf_expand_label`, `derive_secret`, `finished_key`, `verify_data`,
  `check_verify_data` (constant time; also the PSK binder), `next_traffic_secret`
  (KeyUpdate), `resumption_psk` (4.6.1), `derive_traffic_keys` (7.3). `H` is any
  `crypto::hash`. Secrets are `secret_bytes<N>`: move-only, wiped on destruction and on
  move, copied only by `clone()`.
- `vtr/tls/suites.hpp`: `aes_128_gcm_sha256`, `aes_256_gcm_sha384`,
  `chacha20_poly1305_sha256` (code point, hash, AEAD, record limit) and
  `suite_list<...>` (`contains`, `visit` by code point: a fold, so only listed suites are
  compiled in); `default_suites` lists all three.
- `vtr/tls/record.hpp` (RFC 8446 5): `frame_record` (is a whole record there; refuses
  unknown types and oversized lengths from the header), `open_plaintext` and
  `write_plaintext_record` for records before keys, `record_protection<Suite>` per
  direction (`seal` into a caller buffer, in place when the content is already at
  `out[5]`; `open` in place; `update_key` for KeyUpdate; `key_update_due`), and
  `receive_rules` (the change_cipher_spec window and the early-data skip budget the
  handshake sets). The file comment lists every check and its alert.
- `vtr/tls/handshake.hpp` (RFC 8446 4): `parse_*` for ClientHello, ServerHello (a
  HelloRetryRequest is recognized by its random), EncryptedExtensions, Certificate (a
  lazily read entry list), CertificateVerify, Finished, NewSessionTicket, KeyUpdate and
  EndOfEarlyData; `parse_extensions` (the 4.2 rules); typed decoders for
  supported_versions, supported_groups, signature_algorithms(_cert), key_share,
  server_name, ALPN, pre_shared_key (with the binder truncation point),
  psk_key_exchange_modes, cookie and early_data; `write_*` for each message and
  extension; `handshake_reader` (reassembly).
- `vtr/tls/wire.hpp`: the bounds-checked `reader` and `writer` the codec uses.
- `vtr/tls/alert.hpp`: `alert`, `level_of`, `result<T>`.

Example: `examples/records.cpp` (derive keys, seal a padded record, frame and open it,
write a KeyUpdate).

Untrusted input: records from the network (`tls_record_fuzz`) and handshake messages
(`tls_handshake_fuzz`), both seeded from RFC 8448.
Footprint gate: `tls_footprint`

## Ownership, cancellation, allocation

Nothing allocates or blocks. Received records are opened in the caller's buffer; the
returned content is a view into it. Parsed messages are views into the message bytes,
which must outlive them; a `handshake_reader` returns a message that lies whole in a
record as a view into that record (no copy) and copies only a message split across
records into the storage the caller gives it. `record_protection<Suite>` holds the
traffic secret, the keyed AEAD and the IV (with AES-GCM, 1,232 bytes of key schedule;
see crypto's README) and wipes them when it dies. No coroutines.

## Limits and frames

- Records: 2^14 bytes of plaintext, 2^14 + 1 of inner plaintext, 2^14 + 256 of
  ciphertext (`max_record` = 16,645 bytes is the receive buffer a caller needs).
- A key seals at most `Suite::max_records` records: floor(2^24.5) for AES-GCM (RFC 8446
  5.5), 2^64 - 1 for ChaCha20-Poly1305; `key_update_due()` is true from half of it.
  Sequence numbers stop at 2^64 - 2 in both directions (decision 0046).
- At most 32 extensions per extension block (`max_extensions`; more is decode_error), 16
  key shares per ClientHello (`max_key_shares`; more is illegal_parameter). An
  `extension_list` is 776 bytes, a `key_share_list` 392 bytes (x86-64).
- The largest handshake message split across records is the reassembly storage the
  caller provides (more is illegal_parameter).
- HKDF-Expand-Label: labels up to 249 bytes, contexts up to 255.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- The padding of a received record is stripped by scanning from the end, in time
  proportional to the padding (RFC 8446 5.4 discusses this channel); the padding length
  is bounded by the record length, which is visible anyway.
- Nothing sends a KeyUpdate yet (no connection layer): a sender that reaches an AES-GCM
  key's limit stops sealing (internal_error) instead of rekeying. The state machines will
  act on `key_update_due()`.
- Rules that need handshake state are the state machines' (not yet written): which
  message may arrive when, unsolicited extensions in a ServerHello or
  EncryptedExtensions (unsupported_extension), the ClientHello's compression method
  for TLS 1.3, the downgrade sentinel, ticket lifetimes over 7 days. The codec parses
  what these checks need.

## Not supported

The handshake state machines (client, server, HelloRetryRequest flow, resumption, ALPN
and SNI selection, alerts, close_notify), key exchange and signatures (crypto, next),
0-RTT data and client certificates (decision 0045: early data is recognized and
skipped, CertificateRequest is not parsed), record_size_limit (RFC 8449),
max_fragment_length, TLS 1.2 and earlier, compression, exporters beyond the exporter
master secrets (RFC 8446 7.5).

## Verification

- `tls_key_schedule_test`: walks all five RFC 8448 traces (simple 1-RTT, resumed with
  0-RTT, HelloRetryRequest, client authentication, compatibility mode) step by step,
  keeping the transcript from the handshake messages the trace lists (message_hash after
  the HelloRetryRequest, the resumed ClientHello with its binders) and checking every
  extracted and derived secret, every transcript hash the trace prints, every traffic key
  and IV, both Finished values per handshake, the PSK binder (with the truncated
  ClientHello) and the ticket's PSK; SHA-256 and SHA-384 schedules with and without a
  PSK, KeyUpdate secrets, external binder keys and 32-byte keys against Python hashlib
  (`tools/crypto-vectors/tls13_schedule.py`, 84 values); HKDF-Expand-Label's limits;
  verify_data refusing each flipped byte and a short value; secrets wiped on move.
- `tls_record_test`: RFC 8448's 27 protected records (all five traces) opened with the trace's keys at
  their sequence numbers and sealed again byte for byte, its plaintext records framed,
  opened and written again; round trips with all three suites at 0, 1, 100 and 2^14
  bytes with padding; every flipped bit of a record (version bytes and body);
  replay and reordering; the nonce at a 64-bit sequence number against a hand-built
  one; the length limits at max and max + 1 (plaintext, ciphertext, inner); inner
  plaintext of only zeros, each inner type, protected change_cipher_spec; the
  change_cipher_spec window; unprotected records once keyed; early-data skipping within
  and past its budget; the 2^64 - 2 sequence limit on both sides; the AES-GCM record
  limit and `key_update_due`; KeyUpdate on both sides and old-key records refused; seal's
  refusals; in-place seal.
- `tls_handshake_test`: RFC 8448's 39 handshake messages (every one of the five traces
  but the CertificateRequest) parsed and written back byte for byte, each extension in
  scope decoded and encoded again by its typed functions; fields of the simple, HRR and
  resumed hellos; every length field at 0, 1, its maximum and maximum + 1 (or the
  nearest the grammar allows); duplicates, wrong contexts, pre_shared_key not last, 32
  and 33 extensions; every truncation of a ClientHello; reassembly of a four-message
  flight in place, cut into two records at every point, one byte per record, a message
  larger than the storage, boundary checks.
- `tls_record_fuzz_replay`, `tls_handshake_fuzz_replay`: the seed corpora (RFC 8448's
  records and record streams; its messages and flights, written by
  `tools/crypto-vectors/tls_seeds.py`). The record fuzzer checks that refused records
  are left unchanged and opened contents reseal; the handshake fuzzer that every message
  it parses serializes back to the same bytes.
- Benchmarks (`tls_bench`): seal and seal+open of a 16 KiB record with each suite. Not
  yet measured (the development machine is shared; numbers to be taken on a quiet one).
- Mutations (`tools/mutate.py`, 84 in all; 82 killed): every HKDF-Expand-Label field
  (prefix, the length's high byte with a 300-byte output, context length, limits), the
  PSK into the early secret, each label (binders, early, handshake, application,
  exporter, resumption, derived, finished, traffic upd, key, iv), the ticket nonce,
  message_hash's type, the whole verify_data compared, the wipe on move; the record
  layer's outer type set, plaintext and ciphertext limits at max + 1, framing waiting for
  the body, empty handshake, alert length, the change_cipher_spec window and value, the
  early-data budget with and without keys and its end, unprotected records once keyed,
  the inner limit, all-zero inner plaintext, protected change_cipher_spec, protected
  alert length and empty handshake, a lone tag, the nonce byte order, the AEAD record
  limit, the receive sequence limit, key_update_due at half, the sequence reset on
  KeyUpdate, seal's inner limit and empty handshake; the codec's duplicate and context
  rules (cookie), the extension count, pre_shared_key last, every length minimum and
  maximum listed in Limits, even-length lists, ServerHello compression, the whole HRR
  random, cert_data and entry extensions, Finished and KeyUpdate values, one key share
  per group, host_name type, one name, NUL, ALPN names and the server's single name,
  binder count and size, cookie, the message limit (both paths), push before draining,
  the zero-copy path, the storage reset. Equivalent (not killable): the maxima of
  supported_versions (255) and signature_algorithms (0xffff), where an odd length is
  refused by the even-length check anyway. The ALPN loop's stop on a failed read (a spin
  found by the length tests) shows as a test timeout. Specs: `build/tls_mutations*.json`
  in the session; rerun with `tools/mutate.py --spec`.

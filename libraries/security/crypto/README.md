# crypto

Status: experimental (0.1.0). Not reviewed for production use. Decision 0045.

Established cryptographic primitives, written from the standards, for the project's TLS
stack and anything else that needs them. Portable (no OS or hardware API), freestanding,
no allocation, no exceptions. Phase 10 adds the rest of decision 0045's set (AEADs, key
exchange, signatures, a DRBG); this is the first slice.

## API

- `vtr/crypto/sha2.hpp`: `sha256`, `sha384`, `sha512` (FIPS 180-4). `update(span)`,
  `finish()` (const: reads a running hash, which can continue; copying forks it), and
  `hash(span)` in one call.
- `vtr/crypto/hmac.hpp`: `hmac<H>` (RFC 2104) over any `hash`: keyed once, then
  `update`/`finish` per message (copy the keyed object to reuse the key);
  `hkdf_extract<H>` and `hkdf_expand<H>` (RFC 5869).
- `vtr/crypto/chacha20_poly1305.hpp`: `chacha20_poly1305` (RFC 8439 AEAD; `seal`,
  `open`, in place allowed, nothing written on a refused tag), and its parts
  `chacha20_block`, `chacha20_xor` and `poly1305`.
- `vtr/crypto/concepts.hpp`: the `hash` and `aead` contracts the TLS stack is written
  against.
- `vtr/crypto/bytes.hpp`: big- and little-endian loads and stores, `wipe` (stores the
  optimizer cannot drop), constant-time `equal`.

Example: `examples/digest.cpp` (a digest, an HMAC tag and an HKDF key).

Untrusted input: AEAD records and their associated data (from the wire, through TLS), fuzzed by `crypto_aead_fuzz` (forgeries refused with nothing written, round trips)
Footprint gate: `crypto_footprint`

## Ownership, cancellation, allocation

Nothing allocates or blocks. Hash and HMAC objects hold their state inline (SHA-256 112
bytes, SHA-512 216 bytes, an HMAC twice its hash) and wipe it in their destructors; the
compression functions wipe their message schedules. Digests are returned by value as
`std::array`; a caller that treats one as a secret (an HKDF PRK) wipes it.

## Limits and frames

- Message lengths are counted in bytes in 64 bits: up to 2^61 - 1 bytes (the bit length
  must fit 64 bits for SHA-256; SHA-512's 128-bit field is written from the same count).
- `hkdf_expand` refuses more than 255 hash lengths of output (RFC 5869), leaving `out`
  untouched.
- No coroutines.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- The SHA-2 code is portable scalar code with no secret-dependent branches or indices;
  there is no SHA-NI or ARMv8 SHA path yet (the development machine has no SHA-NI).

## Not supported

SHA-1, MD5, SHA-224, SHA-512/224 and SHA-512/256, SHA-3; bit-oriented (non-byte)
messages.

## Verification

- `crypto_hash_test`: the NIST CAVP byte-oriented files for SHA-256, SHA-384 and SHA-512
  (ShortMsg, LongMsg and Monte Carlo; SHA-384's and SHA-512's LongMsg trimmed to their
  first 32 cases to keep the tree small), the CAVP HMAC file's SHA-2 sections (900
  cases, truncated tags), and the Wycheproof HMAC and HKDF sets for each hash (including
  modified tags and oversized HKDF output); FIPS 180-4 examples, RFC 4231 case 6;
  incremental input split at every position, finish-and-continue, padding at the block
  boundaries.
- `crypto_aead_test`: RFC 8439's ChaCha20 block, encryption and Poly1305 examples; the
  Wycheproof ChaCha20-Poly1305 set (325 cases; those with nonces other than 96 bits
  cannot be expressed through the type and are marked invalid there); 150 Poly1305
  edge cases checked against OpenSSL (`tools/crypto-vectors/poly1305_edges.py`: largest
  r, s all ones, accumulators constructed at p - 2 to 2^130 - 2, a carry through two
  full limbs, every length 0 to 80), whole and in 7-byte pieces; in-place seal and
  open; wrong sizes and every flipped bit of ciphertext, tag, aad and nonce refused.
- `crypto_ct_test` (decision 0045's constant-time check): the hashes, HMAC, HKDF,
  `equal` and ChaCha20-Poly1305 run under valgrind memcheck with keys and messages
  marked undefined; a secret-dependent branch or memory index is an error. The only
  exemption is `detail::declassify` at a public decision (an AEAD's accept or reject).
  It compiles the library's sources again with that hook active, with the same flags.
  `crypto_ct_planted` is the control: a secret-indexed load and a secret branch with a
  side effect must fail it (an early-exit comparison does not: clang -O2 makes it a
  branchless vector compare). Registered on the non-sanitizer presets; a skip without
  valgrind.
- `crypto_aead_fuzz`: random records refused with nothing written; round trips.
- Vectors are in `tests/vectors/`: the CAVP `.rsp` files as published (downloaded
  2026-12-11) and Wycheproof JSON converted with `tools/crypto-vectors/wycheproof.py`.
- Mutations (all killed; `tools/mutate.py`): a SHA-256 and a SHA-512 round constant, a
  SHA-384 IV word, the padding spill condition, the bit length, the partial-block
  buffering, HMAC's long-key hashing (above and at the block size) and outer hash,
  HKDF's chaining and output limit, `equal` skipping a byte, `wipe`; ChaCha20's quarter
  round and counter, Poly1305's clamp, reduction by 5, final subtraction of p, every
  final carry, the pad's carry, the partial-block terminator and buffering, the AEAD's
  aad padding and length, plaintext written before the tag check, and seal's size
  check. One equivalent mutant: open's explicit "shorter than a tag" check (without it
  the size wraps and the max_message check refuses it).

## Benchmarks

`crypto_bench`: SHA-256 and SHA-512 of 16 KiB, HMAC-SHA-256 of 64 bytes with the key
set up once, one HKDF-SHA-256 expansion. Not yet measured: the machine's load was 42 on
2026-12-11 (other sessions' builds); the numbers land with the AEAD benchmarks, on a
quiet machine.
